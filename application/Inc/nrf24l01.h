/**
 ******************************************************************************
 * @file           : nrf24l01.h
 * @brief          : Header for nrf24l01.c — nRF24L01(+) wireless driver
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
 */

#ifndef __NRF24L01_H__
#define __NRF24L01_H__

#include "periphery.h"
#include "stm32f10x.h"
#include "stm32f10x_conf.h"

/* ---------- nRF24L01 SPI Commands ---------------------------------------- */
#define NRF24_CMD_R_REGISTER   0x00
#define NRF24_CMD_W_REGISTER   0x20
#define NRF24_CMD_R_RX_PAYLOAD 0x61
#define NRF24_CMD_W_TX_PAYLOAD 0xA0
#define NRF24_CMD_FLUSH_TX	   0xE1
#define NRF24_CMD_FLUSH_RX	   0xE2
#define NRF24_CMD_REUSE_TX_PL  0xE3
#define NRF24_CMD_NOP		   0xFF

#define NRF24_REGISTER_MASK 0x1F

/* ---------- nRF24L01 Register Map ---------------------------------------- */
#define NRF24_REG_CONFIG	  0x00
#define NRF24_REG_EN_AA		  0x01
#define NRF24_REG_EN_RXADDR	  0x02
#define NRF24_REG_SETUP_AW	  0x03
#define NRF24_REG_SETUP_RETR  0x04
#define NRF24_REG_RF_CH		  0x05
#define NRF24_REG_RF_SETUP	  0x06
#define NRF24_REG_STATUS	  0x07
#define NRF24_REG_OBSERVE_TX  0x08
#define NRF24_REG_RPD		  0x09
#define NRF24_REG_RX_ADDR_P0  0x0A
#define NRF24_REG_RX_ADDR_P1  0x0B
#define NRF24_REG_TX_ADDR	  0x10
#define NRF24_REG_RX_PW_P0	  0x11
#define NRF24_REG_RX_PW_P1	  0x12
#define NRF24_REG_FIFO_STATUS 0x17
#define NRF24_REG_DYNPD		  0x1C
#define NRF24_REG_FEATURE	  0x1D

/* ---------- Bit Definitions ---------------------------------------------- */
/* CONFIG register */
#define NRF24_CFG_MASK_RX_DR  (1 << 6)
#define NRF24_CFG_MASK_TX_DS  (1 << 5)
#define NRF24_CFG_MASK_MAX_RT (1 << 4)
#define NRF24_CFG_EN_CRC	  (1 << 3)
#define NRF24_CFG_CRCO		  (1 << 2)
#define NRF24_CFG_PWR_UP	  (1 << 1)
#define NRF24_CFG_PRIM_RX	  (1 << 0)

/* STATUS register */
#define NRF24_STATUS_RX_DR	 (1 << 6)
#define NRF24_STATUS_TX_DS	 (1 << 5)
#define NRF24_STATUS_MAX_RT	 (1 << 4)
#define NRF24_STATUS_TX_FULL (1 << 0)

/* RF_SETUP register */
#define NRF24_RF_DR_LOW	  (1 << 5) /* 250 kbps */
#define NRF24_RF_DR_HIGH  (1 << 3) /* 2 Mbps  */
#define NRF24_RF_PWR_0DBM (0x03 << 1)

/* ---------- SPI Mode for nRF24L01 (Mode 0) ------------------------------- */
#define NRF24_SPI_MODE 0x00 /* CPOL=0, CPHA=0 */

/* ---------- Max payload size --------------------------------------------- */
#define NRF24_MAX_PAYLOAD 32

/* ---------- Address width ------------------------------------------------ */
#define NRF24_ADDR_WIDTH 5

/* ---------- State Machine ------------------------------------------------ */
typedef enum
{
	NRF_STATE_IDLE = 0,
	NRF_STATE_WRITE_PAYLOAD, /* SPI DMA: writing W_TX_PAYLOAD + data   */
	NRF_STATE_CE_PULSE,		 /* CE is high, waiting 1 TIM2 tick (~500us) */
	NRF_STATE_WAIT_IRQ,		 /* CE low, counting ticks before STATUS read */
	NRF_STATE_READ_STATUS,	 /* SPI DMA: reading STATUS register        */
	NRF_STATE_CLEAR_FLAGS,	 /* SPI DMA: clearing STATUS flags          */
	/* RX states */
	NRF_STATE_RX_POLL_STATUS,  /* SPI DMA: polling STATUS in PRX mode    */
	NRF_STATE_RX_READ_PAYLOAD, /* SPI DMA: reading RX payload            */
	NRF_STATE_RX_CLEAR_FLAGS,  /* SPI DMA: clearing flags after RX       */
} nrf24_state_t;

/* ---------- Public API --------------------------------------------------- */

/**
 * @brief  Initialize nRF24L01 module (blocking, call before TIM2 starts)
 * @param  ce_pin:  index into pin_config[] for CE pin
 * @param  csn_pin: index into pin_config[] for CSN pin
 */
void NRF24_Init (int8_t ce_pin, int8_t csn_pin);

/**
 * @brief  Start a non-blocking TX transfer via DMA
 * @param  data: pointer to payload data
 * @param  len:  payload length (1..32)
 * @retval 0 = started, 1 = busy
 */
uint8_t NRF24_Send (uint8_t * data, uint8_t len);

/**
 * @brief  Check if nRF24 is currently busy with a transfer
 * @retval 1 = busy, 0 = idle
 */
uint8_t NRF24_IsBusy (void);

/**
 * @brief  Check if nRF24 module was initialized and is enabled
 * @retval 1 = enabled, 0 = disabled
 */
uint8_t NRF24_IsEnabled (void);

/**
 * @brief  Advance the nRF24 state machine (call from TIM2_IRQHandler)
 */
void NRF24_Process (void);

/**
 * @brief  Handle SPI DMA RX Complete for nRF24 (call from DMA1_Ch2 ISR)
 */
void NRF24_HandleDmaRxComplete (void);

/**
 * @brief  Check if nRF24 owns the current SPI DMA transfer
 * @retval 1 = nRF24 is the active SPI device, 0 = not
 */
uint8_t NRF24_IsSpiActive (void);

/* --- RX / PRX-PTX switching API --- */

/**
 * @brief  Switch to RX (PRX) mode and start listening
 */
void NRF24_StartListening (void);

/**
 * @brief  Stop RX mode (switch to standby)
 */
void NRF24_StopListening (void);

/**
 * @brief  Switch from PRX to PTX mode for sending a response
 *         CE is lowered, CONFIG.PRIM_RX cleared
 */
void NRF24_SwitchToTx (void);

/**
 * @brief  Switch from PTX back to PRX mode after sending
 *         CONFIG.PRIM_RX set, CE raised
 */
void NRF24_SwitchToRx (void);

/**
 * @brief  Check if nRF24 is in PRX (receive) mode
 * @retval 1 = PRX mode, 0 = PTX or disabled
 */
uint8_t NRF24_IsRxMode (void);

/**
 * @brief  Get received RX data if available
 * @param  buf: buffer to copy data into (must be >= 32 bytes)
 * @param  len: pointer to store actual data length
 * @retval 0 = data copied, 1 = no data available
 */
uint8_t NRF24_GetRxData (uint8_t * buf, uint8_t * len);

/**
 * @brief  Peek received RX data if available without clearing the ready flag
 * @param  buf: buffer to copy data into (must be >= 32 bytes)
 * @param  len: pointer to store actual data length
 * @retval 0 = data copied, 1 = no data available
 */
uint8_t NRF24_PeekRxData (uint8_t * buf, uint8_t * len);

#endif /* __NRF24L01_H__ */
