/**
 ******************************************************************************
 * @file           : nrf24l01.c
 * @brief          : nRF24L01(+) wireless driver — SPI1 shared with sensors
 *
 *     FreeJoy software for game device controllers
 *     Copyright (C) 2020  Yury Vostrenkov (yuvostrenkov@gmail.com)
 *
 *     This program is free software: you can redistribute it and/or modify
 *     it under the terms of the GNU General Public License as published by
 *     the Free Software Foundation, either version 3 of the License, or
 *     (at your option) any later version.
 *
 ******************************************************************************
 *
 * TX State Machine:
 *   IDLE
 *     → NRF24_Send() called
 *     → DMA: W_TX_PAYLOAD + data  → state = WRITE_PAYLOAD
 *   WRITE_PAYLOAD  (DMA RX complete ISR)
 *     → CSN high, CE high
 *     → state = CE_PULSE  (CE stays high for minimum 1 TIM2 tick = 500us > 10us
 * spec) CE_PULSE  (NRF24_Process, next tick) → CE low → state = WAIT_IRQ  (wait
 * for nRF to complete TX, poll STATUS) WAIT_IRQ  (NRF24_Process, each tick) →
 * counter++ → if counter > 0: DMA: NOP  → state = READ_STATUS READ_STATUS  (DMA
 * RX complete ISR) → read nrf24_spi_rx_buf[0] = STATUS → if TX_DS or MAX_RT:
 * DMA W_REGISTER STATUS clear → state = CLEAR_FLAGS → else: state = WAIT_IRQ
 * (retry next tick) CLEAR_FLAGS  (DMA RX complete ISR) → state = IDLE
 *
 ******************************************************************************
 */

#include "nrf24l01.h"
#include "spi.h"
#include "string.h"

/* ---------- Default RF Configuration (TODO: move to dev_config_t) -------- */
// TODO: Make these configurable via dev_config_t and FreeJoy Configurator
static const uint8_t nrf24_default_addr[NRF24_ADDR_WIDTH] = { 0xE7, 0xE7, 0xE7, 0xE7, 0xE7 };
#define NRF24_DEFAULT_RF_CHANNEL 93 // TODO: configurable channel (0..125)

/* How many TIM2 ticks (~500us each) to wait after CE-low before reading STATUS.
 * nRF24 TX without auto-ack takes ~130us.
 * We use 1 tick = 500us — safe margin for no-ack transmission. */
#define NRF24_TX_WAIT_TICKS 1

/* Max STATUS read retries before giving up and returning to IDLE */
#define NRF24_STATUS_MAX_RETRIES 20

/* ---------- Private Variables -------------------------------------------- */
volatile nrf24_state_t nrf24_state = NRF_STATE_IDLE; // static
uint8_t nrf24_enabled = 0;
static uint8_t nrf24_spi_active = 0;
static uint8_t nrf24_rx_mode = 0; /* 1 = PRX mode, 0 = PTX mode */

static int8_t nrf24_ce_pin = -1;
static int8_t nrf24_csn_pin = -1;

/* Wait counter used in WAIT_IRQ, CE_PULSE, and RX poll states */
volatile uint8_t nrf24_wait_cnt = 0;

/* How often to poll STATUS in PRX mode (in TIM2 ticks, ~500us each) */
#define NRF24_RX_POLL_TICKS 2

/* Debug counters for monitoring nRF24L01 activity */
volatile uint32_t nrf24_send_attempts = 0;
volatile uint32_t nrf24_send_successes = 0;
volatile uint32_t nrf24_tx_ds_count = 0;  // TX_DS interrupts
volatile uint32_t nrf24_max_rt_count = 0; // MAX_RT interrupts

/* SPI TX/RX buffers — MUST be in static RAM (alive during DMA transfer) */
static uint8_t nrf24_spi_tx_buf[NRF24_MAX_PAYLOAD + 1];
static uint8_t nrf24_spi_rx_buf[NRF24_MAX_PAYLOAD + 1];

/* Pending TX payload copy */
static uint8_t nrf24_payload_len = 0;

/* RX data buffer */
static uint8_t nrf24_rx_buf[NRF24_MAX_PAYLOAD];
static uint8_t nrf24_rx_len = 0;
static volatile uint8_t nrf24_rx_ready = 0;

/* ---------- Private: CSN / CE GPIO helpers ------------------------------- */
static inline void NRF24_CSN_Low (void) { pin_config[nrf24_csn_pin].port->BRR = pin_config[nrf24_csn_pin].pin; }

static inline void NRF24_CSN_High (void) { pin_config[nrf24_csn_pin].port->BSRR = pin_config[nrf24_csn_pin].pin; }

static inline void NRF24_CE_Low (void) { pin_config[nrf24_ce_pin].port->BRR = pin_config[nrf24_ce_pin].pin; }

static inline void NRF24_CE_High (void) { pin_config[nrf24_ce_pin].port->BSRR = pin_config[nrf24_ce_pin].pin; }

/* ---------- Private: Blocking SPI (init only — runs before TIM2) --------- */
static void NRF24_SPI_SetFullDuplexMode0 (void)
{
	/* Disable SPI before modifying CR1 */
	SPI1->CR1 &= ~SPI_CR1_SPE;
	uint16_t cr1 = SPI1->CR1;
	cr1 &= ~(SPI_CR1_BIDIMODE | SPI_CR1_BIDIOE | SPI_CR1_RXONLY | SPI_CR1_CPOL | SPI_CR1_CPHA);
	/* NRF24_SPI_MODE = 0x00 → CPOL=0, CPHA=0 */
	SPI1->CR1 = cr1 | SPI_CR1_SPE;
	(void)SPI1->DR; /* clear RXNE */
}

static uint8_t NRF24_SPI_TransferByte (uint8_t data)
{
	while (!(SPI1->SR & SPI_SR_TXE));
	SPI1->DR = data;
	while (!(SPI1->SR & SPI_SR_RXNE));
	return (uint8_t)SPI1->DR;
}

static void NRF24_WriteReg (uint8_t reg, uint8_t value)
{
	NRF24_SPI_SetFullDuplexMode0 ();
	NRF24_CSN_Low ();
	NRF24_SPI_TransferByte (NRF24_CMD_W_REGISTER | (reg & NRF24_REGISTER_MASK));
	NRF24_SPI_TransferByte (value);
	while (SPI1->SR & SPI_SR_BSY);
	NRF24_CSN_High ();
}

static uint8_t NRF24_ReadReg (uint8_t reg)
{
	NRF24_SPI_SetFullDuplexMode0 ();
	NRF24_CSN_Low ();
	NRF24_SPI_TransferByte (NRF24_CMD_R_REGISTER | (reg & NRF24_REGISTER_MASK));
	uint8_t value = NRF24_SPI_TransferByte (NRF24_CMD_NOP);
	while (SPI1->SR & SPI_SR_BSY);
	NRF24_CSN_High ();
	return value;
}

static void NRF24_WriteRegMulti (uint8_t reg, const uint8_t * data, uint8_t len)
{
	NRF24_SPI_SetFullDuplexMode0 ();
	NRF24_CSN_Low ();
	NRF24_SPI_TransferByte (NRF24_CMD_W_REGISTER | (reg & NRF24_REGISTER_MASK));
	for (uint8_t i = 0; i < len; i++)
	{
		NRF24_SPI_TransferByte (data[i]);
	}
	while (SPI1->SR & SPI_SR_BSY);
	NRF24_CSN_High ();
}

static void NRF24_SendCommand (uint8_t cmd)
{
	NRF24_SPI_SetFullDuplexMode0 ();
	NRF24_CSN_Low ();
	NRF24_SPI_TransferByte (cmd);
	while (SPI1->SR & SPI_SR_BSY);
	NRF24_CSN_High ();
}

/* ---------- Private: Start non-blocking DMA SPI transfer ----------------- */
static void NRF24_StartDmaTransfer (uint8_t * tx_data, uint8_t * rx_data, uint16_t len)
{
	nrf24_spi_active = 1;
	NRF24_CSN_Low ();
	SPI_FullDuplex_TransmitReceive (tx_data, rx_data, len, NRF24_SPI_MODE);
}

/* ========================================================================= */
/*                           PUBLIC FUNCTIONS                                */
/* ========================================================================= */

/**
 * @brief  Initialize nRF24L01.
 *         MUST be called before Timers_Init() (i.e. before TIM2 starts).
 *         Uses blocking SPI — safe at init time.
 */
void NRF24_Init (int8_t ce_pin, int8_t csn_pin)
{
	if (ce_pin < 0 || csn_pin < 0) return;

	nrf24_ce_pin = ce_pin;
	nrf24_csn_pin = csn_pin;

	NRF24_CE_Low ();
	NRF24_CSN_High ();

	/* Power-on reset delay: min 100ms per datasheet after VCC stable */
	{
		volatile uint32_t dly = 72000UL * 100; /* ~100ms at 72 MHz */
		while (dly--);
	}

	/* Clear status flags first */
	NRF24_WriteReg (NRF24_REG_STATUS, NRF24_STATUS_RX_DR | NRF24_STATUS_TX_DS | NRF24_STATUS_MAX_RT);

	/* Flush FIFOs */
	NRF24_SendCommand (NRF24_CMD_FLUSH_TX);
	NRF24_SendCommand (NRF24_CMD_FLUSH_RX);

	/* Disable Enhanced ShockBurst: no auto-ack on any pipe */
	NRF24_WriteReg (NRF24_REG_EN_AA, 0x00);

	/* Auto-retransmit disabled (0 retries) */
	NRF24_WriteReg (NRF24_REG_SETUP_RETR, 0x00);

	/* Enable pipe 0 (for auto-ack RX) and pipe 1 (for data RX) */
	NRF24_WriteReg (NRF24_REG_EN_RXADDR, 0x03);

	/* Address width = 5 bytes */
	NRF24_WriteReg (NRF24_REG_SETUP_AW, 0x03);

	/* RF channel */
	NRF24_WriteReg (NRF24_REG_RF_CH, NRF24_DEFAULT_RF_CHANNEL);

	/* RF setup: 1Mbps data rate, 0dBm output power */
	NRF24_WriteReg (NRF24_REG_RF_SETUP, NRF24_RF_PWR_0DBM);

	/* TX address */
	NRF24_WriteRegMulti (NRF24_REG_TX_ADDR, nrf24_default_addr, NRF24_ADDR_WIDTH);

	/* RX pipe 0 address = TX address (required for Enhanced ShockBurst auto-ack)
	 */
	NRF24_WriteRegMulti (NRF24_REG_RX_ADDR_P0, nrf24_default_addr, NRF24_ADDR_WIDTH);

	/* RX pipe 1 address */
	NRF24_WriteRegMulti (NRF24_REG_RX_ADDR_P1, nrf24_default_addr, NRF24_ADDR_WIDTH);

	/* Static payload width for pipe 0 and pipe 1 */
	NRF24_WriteReg (NRF24_REG_RX_PW_P0, NRF24_MAX_PAYLOAD);
	NRF24_WriteReg (NRF24_REG_RX_PW_P1, NRF24_MAX_PAYLOAD);

	/* CONFIG: PRX mode, 2-byte CRC, power up
	 * PRIM_RX = 1  → receiver (default mode for config transfer) */
	NRF24_WriteReg (NRF24_REG_CONFIG, NRF24_CFG_EN_CRC | NRF24_CFG_CRCO | NRF24_CFG_PWR_UP | NRF24_CFG_PRIM_RX);

	/* Wait for standby-I (minimum 1.5ms after PWR_UP) */
	{
		volatile uint32_t dly = 72000UL * 5; /* 5ms — generous margin */
		while (dly--);
	}

	/* Enter PRX mode: raise CE to start listening */
	NRF24_CE_High ();
	nrf24_rx_mode = 1;

	nrf24_state = NRF_STATE_IDLE;
	nrf24_wait_cnt = 0;
	nrf24_enabled = 1;
}

/**
 * @brief  Start a non-blocking TX via DMA.
 *         Returns 0 on success, 1 if busy / invalid.
 */
uint8_t NRF24_Send (uint8_t * data, uint8_t len)
{
	nrf24_send_attempts++; // Increment debug counter

	if (!nrf24_enabled || nrf24_state != NRF_STATE_IDLE) return 1;
	if (len == 0 || len > NRF24_MAX_PAYLOAD) return 1;
	/* Guard: refuse if DMA1 Ch2 is active (sensor SPI transfer in progress).
	 * DMA CCR bit 0 = EN (channel enable), per STM32F10x RM Table 130. */
	if (DMA1_Channel2->CCR & (1U << 0)) return 1;

	/* nRF24L01 requires TX payload length == RX_PW_P1 on receiver (pipe 1).
	 * We always send exactly NRF24_MAX_PAYLOAD (32) bytes, padding with zeros.
	 * This matches the receiver's radio.read(&buf, 32) call. */
	nrf24_spi_tx_buf[0] = NRF24_CMD_W_TX_PAYLOAD;
	memcpy (&nrf24_spi_tx_buf[1], data, len);
	memset (&nrf24_spi_tx_buf[1 + len], 0, NRF24_MAX_PAYLOAD - len); /* zero-pad */

	memset (nrf24_spi_rx_buf, 0, NRF24_MAX_PAYLOAD + 1);

	nrf24_state = NRF_STATE_WRITE_PAYLOAD;
	NRF24_StartDmaTransfer (nrf24_spi_tx_buf, nrf24_spi_rx_buf, NRF24_MAX_PAYLOAD + 1); /* always 33 bytes */

	nrf24_send_successes++; // Increment debug counter
	return 0;
}

/**
 * @brief  Returns 1 if a transfer is in progress.
 */
uint8_t NRF24_IsBusy (void) { return (nrf24_state != NRF_STATE_IDLE) ? 1 : 0; }

/**
 * @brief  Returns 1 if module was successfully initialized.
 */
uint8_t NRF24_IsEnabled (void) { return nrf24_enabled; }

/**
 * @brief  Returns 1 if nRF24 currently owns the SPI DMA bus.
 */
uint8_t NRF24_IsSpiActive (void) { return nrf24_spi_active; }

/**
 * @brief  Advance the TX state machine.
 *         Call every TIM2 tick (500µs) from TIM2_IRQHandler.
 */
 uint32_t nrf_process = 0;
void NRF24_Process (void)
{
	if (!nrf24_enabled) return;
	nrf_process++;

	switch (nrf24_state)
	{
		/* ------------------------------------------------------------------ */
		case NRF_STATE_IDLE:
			/* In PRX mode: periodically poll STATUS to check for received data */
			if (nrf24_rx_mode)
			{
				nrf24_wait_cnt++;
				if (nrf24_wait_cnt >= NRF24_RX_POLL_TICKS)
				{
					/* Guard: don't start DMA if SPI bus is busy */
					if (DMA1_Channel2->CCR & (1U << 0)) break;

					nrf24_wait_cnt = 0;
					nrf24_spi_tx_buf[0] = NRF24_CMD_NOP;
					nrf24_spi_rx_buf[0] = 0;
					nrf24_state = NRF_STATE_RX_POLL_STATUS;
					NRF24_StartDmaTransfer (nrf24_spi_tx_buf, nrf24_spi_rx_buf, 1);
				}
			}
			break;

		/* ------------------------------------------------------------------ */
		case NRF_STATE_CE_PULSE:
			/* CE has been high since WRITE_PAYLOAD completed.
			 * We must ensure it stays high for >10us. By waiting for 1 full
			 * TIM2 tick (wait_cnt >= 1), we guarantee at least 500us. */
			nrf24_wait_cnt++;
			if (nrf24_wait_cnt >= 1)
			{
				NRF24_CE_Low ();
				nrf24_wait_cnt = 0;
				nrf24_state = NRF_STATE_WAIT_IRQ;
			}
			break;

		/* ------------------------------------------------------------------ */
		case NRF_STATE_WAIT_IRQ:
			/* Wait NRF24_TX_WAIT_TICKS before reading STATUS. */
			nrf24_wait_cnt++;
			if (nrf24_wait_cnt >= NRF24_TX_WAIT_TICKS)
			{
				/* Guard: don't start DMA if SPI bus is busy */
				if (DMA1_Channel2->CCR & (1U << 0)) break;

				/* Read STATUS: NOP command → STATUS byte returned in rx[0] */
				nrf24_spi_tx_buf[0] = NRF24_CMD_NOP;
				nrf24_spi_rx_buf[0] = 0;
				nrf24_state = NRF_STATE_READ_STATUS;
				NRF24_StartDmaTransfer (nrf24_spi_tx_buf, nrf24_spi_rx_buf, 1);
			}
			break;

		default:
			/* All other states driven by DMA ISR */
			break;
	}
}

/**
 * @brief  Called from DMA1_Channel2_IRQHandler when nRF24 owns the SPI bus.
 */
void NRF24_HandleDmaRxComplete (void)
{
	uint8_t status;

	nrf24_spi_active = 0;
	NRF24_CSN_High ();

	switch (nrf24_state)
	{
		/* ------------------------------------------------------------------ */
		case NRF_STATE_WRITE_PAYLOAD:
			/* Payload loaded into nRF TX FIFO.
			 * Raise CE to start transmission. CE stays high until next tick. */
			NRF24_CE_High ();
			nrf24_state = NRF_STATE_CE_PULSE;
			nrf24_wait_cnt = 0;
			break;

		/* ------------------------------------------------------------------ */
		case NRF_STATE_READ_STATUS:
			status = nrf24_spi_rx_buf[0];

			if (status & NRF24_STATUS_TX_DS)
			{
				/* TX_DS: packet was sent successfully.
				 * Clear the TX_DS bit using blocking SPI (safe here, short operation). */
				nrf24_tx_ds_count++; // Increment debug counter
				NRF24_SPI_SetFullDuplexMode0 ();
				NRF24_CSN_Low ();
				NRF24_SPI_TransferByte (NRF24_CMD_W_REGISTER | NRF24_REG_STATUS);
				NRF24_SPI_TransferByte (NRF24_STATUS_TX_DS);
				while (SPI1->SR & SPI_SR_BSY);
				NRF24_CSN_High ();

				/* Directly go to IDLE - flags cleared, TX complete */
				nrf24_state = NRF_STATE_IDLE;
			}
			else if (status & NRF24_STATUS_MAX_RT)
			{
				/* MAX_RT: max retransmits reached (only when EN_AA enabled).
				 * Clear flag and flush TX FIFO. */
				nrf24_max_rt_count++; // Increment debug counter
				NRF24_SPI_SetFullDuplexMode0 ();
				NRF24_CSN_Low ();
				NRF24_SPI_TransferByte (NRF24_CMD_W_REGISTER | NRF24_REG_STATUS);
				NRF24_SPI_TransferByte (NRF24_STATUS_MAX_RT);
				while (SPI1->SR & SPI_SR_BSY);
				NRF24_CSN_High ();

				/* Flush TX FIFO to clear stuck packet */
				NRF24_SendCommand (NRF24_CMD_FLUSH_TX);

				/* Go to IDLE - ready for next transmission */
				nrf24_state = NRF_STATE_IDLE;
			}
			else
			{
				/* TX not done yet — retry on next WAIT_IRQ ticks */
				nrf24_wait_cnt = 0;
				nrf24_state = NRF_STATE_WAIT_IRQ;
			}
			break;

		/* ------------------------------------------------------------------ */
		case NRF_STATE_CLEAR_FLAGS:
			/* This state should never be reached anymore since we use blocking SPI
			 * for flag clearing. If we get here, something went wrong - go to IDLE. */
			nrf24_state = NRF_STATE_IDLE;
			break;

		/* --- RX states (PRX mode) --- */
		case NRF_STATE_RX_POLL_STATUS:
			status = nrf24_spi_rx_buf[0];
			if (status & NRF24_STATUS_RX_DR)
			{
				/* Data available — read the payload via DMA */
				/* Guard: don't start DMA if SPI bus is busy */
				if (DMA1_Channel2->CCR & (1U << 0))
				{
					nrf24_state = NRF_STATE_IDLE;
					break;
				}
				nrf24_spi_tx_buf[0] = NRF24_CMD_R_RX_PAYLOAD;
				memset (&nrf24_spi_tx_buf[1], NRF24_CMD_NOP, NRF24_MAX_PAYLOAD);
				memset (nrf24_spi_rx_buf, 0, NRF24_MAX_PAYLOAD + 1);
				nrf24_state = NRF_STATE_RX_READ_PAYLOAD;
				NRF24_StartDmaTransfer (nrf24_spi_tx_buf, nrf24_spi_rx_buf, NRF24_MAX_PAYLOAD + 1);
			}
			else
			{
				/* No data — back to IDLE, poll again later */
				nrf24_state = NRF_STATE_IDLE;
			}
			break;

		case NRF_STATE_RX_READ_PAYLOAD:
			/* Payload bytes are in nrf24_spi_rx_buf[1..32] */
			memcpy (nrf24_rx_buf, &nrf24_spi_rx_buf[1], NRF24_MAX_PAYLOAD);
			nrf24_rx_len = NRF24_MAX_PAYLOAD;
			nrf24_rx_ready = 1;

			/* Clear RX_DR flag using blocking SPI (short operation) */
			NRF24_SPI_SetFullDuplexMode0 ();
			NRF24_CSN_Low ();
			NRF24_SPI_TransferByte (NRF24_CMD_W_REGISTER | NRF24_REG_STATUS);
			NRF24_SPI_TransferByte (NRF24_STATUS_RX_DR);
			while (SPI1->SR & SPI_SR_BSY);
			NRF24_CSN_High ();

			nrf24_state = NRF_STATE_IDLE;
			break;

		case NRF_STATE_RX_CLEAR_FLAGS:
			nrf24_state = NRF_STATE_IDLE;
			break;

		default:
			nrf24_state = NRF_STATE_IDLE;
			break;
	}
}

/* ========================================================================= */
/*                    PRX / PTX Mode Switching                               */
/* ========================================================================= */

void NRF24_StartListening (void)
{
	if (!nrf24_enabled) return;

	NRF24_WriteReg (NRF24_REG_CONFIG, NRF24_CFG_EN_CRC | NRF24_CFG_CRCO | NRF24_CFG_PWR_UP | NRF24_CFG_PRIM_RX);

	NRF24_WriteReg (NRF24_REG_STATUS, NRF24_STATUS_RX_DR | NRF24_STATUS_TX_DS | NRF24_STATUS_MAX_RT);

	NRF24_SendCommand (NRF24_CMD_FLUSH_RX);
	NRF24_CE_High ();

	nrf24_rx_mode = 1;
	nrf24_state = NRF_STATE_IDLE;
	nrf24_wait_cnt = 0;
}

void NRF24_StopListening (void)
{
	if (!nrf24_enabled) return;

	NRF24_CE_Low ();

	NRF24_WriteReg (NRF24_REG_CONFIG, NRF24_CFG_EN_CRC | NRF24_CFG_CRCO | NRF24_CFG_PWR_UP);

	NRF24_SendCommand (NRF24_CMD_FLUSH_TX);
	NRF24_SendCommand (NRF24_CMD_FLUSH_RX);

	nrf24_rx_mode = 0;
}

void NRF24_SwitchToTx (void)
{
	if (!nrf24_enabled || nrf24_rx_mode == 0) return;

	/* If DMA is actively reading payload, do not interrupt it! */
	if (nrf24_state == NRF_STATE_RX_READ_PAYLOAD || nrf24_state == NRF_STATE_RX_POLL_STATUS) return;

	NRF24_CE_Low ();

	/* Do not clear RX_DR if we are switching to TX mode, we might want to read it later */
	NRF24_WriteReg (NRF24_REG_STATUS, NRF24_STATUS_TX_DS | NRF24_STATUS_MAX_RT);
	NRF24_SendCommand (NRF24_CMD_FLUSH_TX);

	/* Set PTX mode: PRIM_RX = 0 */
	NRF24_WriteReg (NRF24_REG_CONFIG, NRF24_CFG_EN_CRC | NRF24_CFG_CRCO | NRF24_CFG_PWR_UP);

	nrf24_rx_mode = 0;
	nrf24_state = NRF_STATE_IDLE;
	nrf24_wait_cnt = 0;
}

void NRF24_SwitchToRx (void)
{
	if (!nrf24_enabled || nrf24_rx_mode == 1) return;

	NRF24_CE_Low ();

	/* Clear TX flags before switching to RX */
	NRF24_WriteReg (NRF24_REG_STATUS, NRF24_STATUS_TX_DS | NRF24_STATUS_MAX_RT);
	
	/* DO NOT flush RX FIFO - it may contain data! */
	NRF24_SendCommand (NRF24_CMD_FLUSH_TX);

	/* Set PRX mode: PRIM_RX = 1, raise CE */
	NRF24_WriteReg (NRF24_REG_CONFIG, NRF24_CFG_EN_CRC | NRF24_CFG_CRCO | NRF24_CFG_PWR_UP | NRF24_CFG_PRIM_RX);
	NRF24_CE_High ();

	nrf24_rx_mode = 1;
	nrf24_state = NRF_STATE_IDLE;
	nrf24_wait_cnt = 0;
}

uint8_t NRF24_IsRxMode (void) { return nrf24_rx_mode; }
volatile uint32_t qwe_reciv_count = 0;
uint8_t NRF24_GetRxData (uint8_t * buf, uint8_t * len)
{
	if (!nrf24_rx_ready) return 1;
qwe_reciv_count++;
	memcpy (buf, nrf24_rx_buf, nrf24_rx_len);
	*len = nrf24_rx_len;
	nrf24_rx_ready = 0;

	return 0;
}

uint8_t NRF24_PeekRxData (uint8_t * buf, uint8_t * len)
{
	if (!nrf24_rx_ready) return 1;
	memcpy (buf, nrf24_rx_buf, nrf24_rx_len);
	*len = nrf24_rx_len;
	return 0;
}
