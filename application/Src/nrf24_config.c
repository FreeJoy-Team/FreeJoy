/**
 ******************************************************************************
 * @file           : nrf24_config.c
 * @brief          : Configuration transfer over nRF24L01 (CONFIG_IN/CONFIG_OUT)
 *
 *     Mirrors the USB HID config transfer protocol from EP2_OUT_Callback
 *     (usb_endp.c) but adapted for nRF24L01 32-byte packets.
 *
 *     Protocol:
 *       Packet format: [reportId][chunkNum][data x 30]
 *       CONFIG_IN:  host requests chunk N -> FreeJoy responds with data
 *       CONFIG_OUT: host sends chunk N with data -> FreeJoy ACKs next chunk
 *
 *     Two operating modes:
 *       Transmitter (is_rx_mode==0): Receives config via NRF24, responds
 *       Receiver    (is_rx_mode==1): Proxies USB config to transmitter via NRF24
 *
 ******************************************************************************
 */

#include "nrf24_config.h"
#include "common_defines.h"
#include "config.h"
#include "nrf24l01.h"
#include "periphery.h"
#include "string.h"
#include "usb_endp.h"

/* ---------- Private defines ---------------------------------------------- */

/* Bytes per config chunk in nRF24 packet (32 - 2 header bytes) */
#define NRF24_CFG_CHUNK_SIZE 30

/* USB config chunk data size (64 - 2 header bytes, = 2x NRF24 chunks) */
#define USB_CFG_CHUNK_SIZE 60

/* Timeout for config transfer (in milliseconds) */
#define NRF24_CFG_TIMEOUT_MS 300

/* Retry timeout: wait this long for response before re-sending (milliseconds) */
#define PROXY_RETRY_TIMEOUT_MS 20

/* Max number of send retries before aborting */
#define PROXY_MAX_RETRIES 10

/* Global timeout: abort entire config operation if not done (milliseconds) */
#define NRF24_CFG_GLOBAL_TIMEOUT_MS 4000

/* Transmitter connection timeout (in milliseconds) */
#define NRF24_TX_CONNECTED_TIMEOUT_MS 3000

/* ---------- Extern variables --------------------------------------------- */
extern volatile int32_t joy_millis;
volatile extern int32_t configurator_millis;
extern volatile int64_t encoder_ticks;
extern volatile int64_t adc_ticks;
extern volatile int64_t sensors_ticks;
extern volatile int64_t buttons_ticks;
extern dev_config_t dev_config;

/* ========================================================================= */
/*                   TRANSMITTER SIDE (is_rx_mode == 0)                      */
/* ========================================================================= */

/* ---------- Private types ------------------------------------------------ */
typedef enum
{
	NRF_CFG_IDLE,		   /* Waiting for packets (PRX mode)       */
	NRF_CFG_PREPARE_REPLY, /* Packet received, preparing response  */
	NRF_CFG_SENDING_REPLY, /* Switched to PTX, sending response    */
	NRF_CFG_WAIT_TX_DONE,  /* Waiting for NRF24_Send to complete   */
} nrf24_cfg_state_t;

/* ---------- Private variables -------------------------------------------- */
nrf24_cfg_state_t cfg_state = NRF_CFG_IDLE;	// static
static dev_config_t tmp_dev_config;
static uint8_t response_buf[32];
static uint8_t response_len = 0;
uint8_t cfg_active = 0;	   /* 1 = config transfer in progress */ // static
static uint32_t cfg_timeout_ms = 0; /* Timeout timestamp */
static uint32_t cfg_reply_timeout_ms = 0; /* Reply send timeout */
uint32_t cfg_global_timeout_ms = 0; /* Global 4s timeout timestamp */

/* ---------- Private helpers ---------------------------------------------- */

/**
 * @brief  Block joystick reports for 2 seconds (same as USB protocol)
 */
static void BlockJoystick (void)
{
	uint64_t delay = GetMillis () + 2000;
	joy_millis = delay;
	adc_ticks = buttons_ticks = sensors_ticks = encoder_ticks = delay * TICKS_IN_MILLISECOND;
}

/**
 * @brief  Current uptime in milliseconds reduced to 32-bit domain.
 */
static uint32_t GetMillis32 (void) { return (uint32_t)GetMillis (); }

/**
 * @brief  Wrap-safe timeout check for 32-bit millisecond timestamps.
 */
static uint8_t IsTimeoutElapsed (uint32_t deadline_ms)
{
	return (int32_t)(GetMillis32 () - deadline_ms) >= 0;
}

/**
 * @brief  Handle a received CONFIG_IN request
 * @param  rx_buf: received 32-byte packet
 */
static void HandleConfigIn (uint8_t * rx_buf)
{
	uint8_t config_in_cnt = rx_buf[1]; /* requested chunk number */

	uint8_t cfg_count = sizeof (dev_config_t) / NRF24_CFG_CHUNK_SIZE;
	uint8_t last_cfg_size = sizeof (dev_config_t) % NRF24_CFG_CHUNK_SIZE;
	if (last_cfg_size > 0) cfg_count++;

	if ((config_in_cnt > 0) && (config_in_cnt <= cfg_count))
	{
		DevConfigGet (&tmp_dev_config);

		memset (response_buf, 0, sizeof (response_buf));
		response_buf[0] = REPORT_ID_CONFIG_IN;
		response_buf[1] = config_in_cnt;

		if (config_in_cnt == cfg_count && last_cfg_size > 0)
		{
			memcpy (&response_buf[2], (uint8_t *)&tmp_dev_config + NRF24_CFG_CHUNK_SIZE * (config_in_cnt - 1),
					last_cfg_size);
		}
		else
		{
			memcpy (&response_buf[2], (uint8_t *)&tmp_dev_config + NRF24_CFG_CHUNK_SIZE * (config_in_cnt - 1),
					NRF24_CFG_CHUNK_SIZE);
		}

		response_len = 32;
		cfg_reply_timeout_ms = GetMillis32 () + PROXY_RETRY_TIMEOUT_MS;
		cfg_state = NRF_CFG_PREPARE_REPLY;
	}
}

/**
 * @brief  Handle a received CONFIG_OUT packet
 * @param  rx_buf: received 32-byte packet
 */
static void HandleConfigOut (uint8_t * rx_buf)
{
	uint8_t chunk_num = rx_buf[1];

	uint8_t cfg_count = sizeof (dev_config_t) / NRF24_CFG_CHUNK_SIZE;
	uint8_t last_cfg_size = sizeof (dev_config_t) % NRF24_CFG_CHUNK_SIZE;
	if (last_cfg_size > 0) cfg_count++;

	/* Guard against invalid chunk numbers to avoid memory corruption. */
	if (chunk_num == 0 || chunk_num > cfg_count) return;

	/* Copy data chunk into tmp_dev_config */
	if (chunk_num == cfg_count && last_cfg_size > 0)
	{
		memcpy ((uint8_t *)&tmp_dev_config + NRF24_CFG_CHUNK_SIZE * (chunk_num - 1), &rx_buf[2], last_cfg_size);
	}
	else if (chunk_num > 0)
	{
		memcpy ((uint8_t *)&tmp_dev_config + NRF24_CFG_CHUNK_SIZE * (chunk_num - 1), &rx_buf[2], NRF24_CFG_CHUNK_SIZE);
	}

	if (chunk_num < cfg_count) /* More chunks expected - request next */
	{
		memset (response_buf, 0, sizeof (response_buf));
		response_buf[0] = REPORT_ID_CONFIG_OUT;
		response_buf[1] = chunk_num + 1;
		response_len = 32;
		cfg_reply_timeout_ms = GetMillis32 () + PROXY_RETRY_TIMEOUT_MS;
		cfg_state = NRF_CFG_PREPARE_REPLY;

		/* Update timeout */
		cfg_timeout_ms = GetMillis32 () + NRF24_CFG_TIMEOUT_MS;
	}
	else /* Last chunk received */
	{
		/* Check firmware version */
		if ((tmp_dev_config.firmware_version & 0xFFF0) != (FIRMWARE_VERSION & 0xFFF0))
		{
			/* Report error */
			memset (response_buf, 0, sizeof (response_buf));
			response_buf[0] = REPORT_ID_CONFIG_OUT;
			response_buf[1] = 0xFE;
			response_len = 32;
			cfg_reply_timeout_ms = GetMillis32 () + PROXY_RETRY_TIMEOUT_MS;
			cfg_state = NRF_CFG_PREPARE_REPLY;
		}
		else
		{
			/* Config valid - save and reset */
			tmp_dev_config.firmware_version = FIRMWARE_VERSION;
			DevConfigSet (&tmp_dev_config);
			NVIC_SystemReset ();
		}
	}
}

/**
 * @brief  Transmitter-side config process (existing logic)
 */
volatile uint32_t qwe_reciv_param = 0;
volatile uint32_t cfgProccRepId = 0;
volatile uint32_t cfgProccReciv = 0;
static void TransmitterConfigProcess (void)
{
	uint8_t rx_buf[32];
	uint8_t rx_len;

	switch (cfg_state)
	{
		case NRF_CFG_IDLE:
			/* Check if we received a packet */
			if (NRF24_PeekRxData (rx_buf, &rx_len) == 0)
			{
				uint8_t report_id = rx_buf[0];
				
				// Only consume CONFIG packets; or PARAM ping if we are the Joystick
				if (report_id == REPORT_ID_CONFIG_IN || report_id == REPORT_ID_CONFIG_OUT || report_id == REPORT_ID_PARAM)
				{
					NRF24_GetRxData (rx_buf, &rx_len);
					cfgProccRepId = report_id;
					cfgProccReciv++;
					if (report_id == REPORT_ID_PARAM)
					{
						qwe_reciv_param++;
						configurator_millis = GetMillis () + 30000;
						//return;
					}
					else if (report_id == REPORT_ID_CONFIG_IN)
					{
						BlockJoystick ();
						cfg_active = 1;
						cfg_global_timeout_ms = GetMillis32 () + NRF24_CFG_GLOBAL_TIMEOUT_MS;
						HandleConfigIn (rx_buf);
					}
					else if (report_id == REPORT_ID_CONFIG_OUT)
					{
						BlockJoystick ();
						cfg_active = 1;
						cfg_global_timeout_ms = GetMillis32 () + NRF24_CFG_GLOBAL_TIMEOUT_MS;
						cfg_timeout_ms = GetMillis32 () + NRF24_CFG_TIMEOUT_MS;
						HandleConfigOut (rx_buf);
					}
				}
			}

			/* Timeout check for CONFIG_OUT in progress */
			if (cfg_active && cfg_timeout_ms > 0 && IsTimeoutElapsed (cfg_timeout_ms))
			{
				/* Timeout - abort config transfer */
				cfg_active = 0;
				cfg_global_timeout_ms = 0;
				cfg_timeout_ms = 0;
				cfg_state = NRF_CFG_IDLE;
			}
			break;

		case NRF_CFG_PREPARE_REPLY:
		{
			/* Disable TIM2 to prevent NRF24_Process() from starting
			 * a DMA poll between our IsBusy check and SwitchToTx. */
			NVIC_DisableIRQ (TIM2_IRQn);
			uint8_t busy = NRF24_IsBusy ();
			if (!busy)
			{
				if (NRF24_IsRxMode ())
				{
					NRF24_SwitchToTx ();
				}
			}
			NVIC_EnableIRQ (TIM2_IRQn);

			if (busy)
			{
				if (IsTimeoutElapsed (cfg_reply_timeout_ms))
				{
					cfg_state = NRF_CFG_IDLE;
				}
				break;
			}
			cfg_reply_timeout_ms = GetMillis32 () + PROXY_RETRY_TIMEOUT_MS;
			cfg_state = NRF_CFG_SENDING_REPLY;
			break;
		}

		case NRF_CFG_SENDING_REPLY:
			/* Try to send the response */
			if (NRF24_Send (response_buf, response_len) == 0)
			{
				cfg_reply_timeout_ms = GetMillis32 () + PROXY_RETRY_TIMEOUT_MS;
				cfg_state = NRF_CFG_WAIT_TX_DONE;
			}
			else if (IsTimeoutElapsed (cfg_reply_timeout_ms))
			{
				/* NRF24 stuck busy — abort reply, switch back to RX */
				NRF24_SwitchToRx ();
				cfg_state = NRF_CFG_IDLE;
			}
			/* If Send returns 1 (busy), we retry on next iteration */
			break;

		case NRF_CFG_WAIT_TX_DONE:
			if (!NRF24_IsBusy ())
			{
				/* Switch back to PRX immediately to be ready for
				 * the next request (saves one main-loop iteration). */
				NRF24_SwitchToRx ();
				cfg_state = NRF_CFG_IDLE;
			}
			else if (IsTimeoutElapsed (cfg_reply_timeout_ms))
			{
				/* TX didn't complete in time — abort and go back to RX */
				NRF24_SwitchToRx ();
				cfg_state = NRF_CFG_IDLE;
			}
			break;
	}
}

/* ========================================================================= */
/*                     RECEIVER SIDE - PROXY (is_rx_mode == 1)               */
/* ========================================================================= */

/* ---------- Proxy types -------------------------------------------------- */
typedef enum
{
	PROXY_IDLE,          /* Waiting for USB request                */
	PROXY_SWITCH_TX,     /* Switch NRF24 to TX mode                */
	PROXY_SEND_NRF,      /* Send NRF24 config packet               */
	PROXY_WAIT_TX_DONE,  /* Wait for NRF24_Send to complete        */
	PROXY_SWITCH_RX,     /* Switch NRF24 back to RX mode           */
	PROXY_WAIT_RESPONSE, /* Wait for response from transmitter     */
} proxy_state_t;

/* ---------- Proxy variables ---------------------------------------------- */
proxy_state_t proxy_state = PROXY_IDLE;	// static
volatile uint8_t proxy_pending  = 0;  /* set from USB ISR           */
static uint8_t proxy_usb_buf[64];            /* buffered USB packet        */
static uint8_t proxy_report_id = 0;          /* CONFIG_IN or CONFIG_OUT    */
static uint8_t proxy_usb_chunk = 0;          /* USB chunk number           */
static uint8_t proxy_nrf_sub   = 0;          /* 0=first, 1=second sub-chunk*/
static uint8_t proxy_need_second = 0;        /* 1 if second sub-chunk needed */
static uint8_t proxy_nrf_resp1[32];          /* first NRF24 response       */
static uint8_t proxy_nrf_resp2[32];          /* second NRF24 response      */
static uint32_t proxy_timeout_ms = 0;        /* timeout timestamp          */
static uint8_t proxy_retry_count = 0;        /* send retry counter         */
static uint8_t proxy_is_last_usb_chunk = 0;  /* 1 if this is last USB chunk*/

/* ---------- Transmitter connection tracking ------------------------------- */
static volatile uint32_t last_tx_activity_ms = 0;

void NRF24_UpdateTransmitterActivity (void)
{
	last_tx_activity_ms = GetMillis32 ();
}

uint8_t NRF24_IsTransmitterConnected (void)
{
	uint32_t now = GetMillis32 ();
	return (uint32_t)(now - last_tx_activity_ms) < NRF24_TX_CONNECTED_TIMEOUT_MS;
}

/* ---------- Proxy public interface --------------------------------------- */

void NRF24_Config_SetProxyRequest (uint8_t * buf, uint8_t len)
{
	if (len > 64) len = 64;
	memcpy (proxy_usb_buf, buf, len);
	proxy_pending = 1;
}

/* ---------- Proxy helpers ------------------------------------------------ */

/**
 * @brief  Calculate total NRF24 config chunk count
 */
static uint8_t GetNrfCfgCount (void)
{
	uint8_t cnt = sizeof (dev_config_t) / NRF24_CFG_CHUNK_SIZE;
	if (sizeof (dev_config_t) % NRF24_CFG_CHUNK_SIZE > 0) cnt++;
	return cnt;
}

/**
 * @brief  Calculate total USB config chunk count
 */
static uint8_t GetUsbCfgCount (void)
{
	uint8_t cnt = sizeof (dev_config_t) / USB_CFG_CHUNK_SIZE;
	if (sizeof (dev_config_t) % USB_CFG_CHUNK_SIZE > 0) cnt++;
	return cnt;
}

/**
 * @brief  Send combined proxy response back to USB
 */
static void ProxySendUsbResponse (void)
{
	if (proxy_report_id == REPORT_ID_CONFIG_IN)
	{
		/* Combine two NRF24 responses into one USB response */
		uint8_t usb_buf[64];
		memset (usb_buf, 0, sizeof (usb_buf));
		usb_buf[0] = REPORT_ID_CONFIG_IN;
		usb_buf[1] = proxy_usb_chunk;
		/* First 30 bytes from resp1 */
		memcpy (&usb_buf[2], &proxy_nrf_resp1[2], NRF24_CFG_CHUNK_SIZE);
		/* Next 30 bytes from resp2 (if available) */
		if (proxy_need_second)
		{
			memcpy (&usb_buf[2 + NRF24_CFG_CHUNK_SIZE], &proxy_nrf_resp2[2], NRF24_CFG_CHUNK_SIZE);
		}
		USB_CUSTOM_HID_SendReport (2, usb_buf, 64);
	}
	else /* REPORT_ID_CONFIG_OUT */
	{
		/* Forward ACK/error back to USB */
		uint8_t * last_resp = proxy_need_second ? proxy_nrf_resp2 : proxy_nrf_resp1;

		if (last_resp[1] == 0xFE)
		{
			/* Error from transmitter */
			uint8_t usb_buf[2];
			usb_buf[0] = REPORT_ID_CONFIG_OUT;
			usb_buf[1] = 0xFE;
			USB_CUSTOM_HID_SendReport (2, usb_buf, 2);
		}
		else
		{
			uint8_t usb_cfg_count = GetUsbCfgCount ();
			if (proxy_usb_chunk < usb_cfg_count)
			{
				/* Request next USB chunk */
				uint8_t usb_buf[2];
				usb_buf[0] = REPORT_ID_CONFIG_OUT;
				usb_buf[1] = proxy_usb_chunk + 1;
				USB_CUSTOM_HID_SendReport (2, usb_buf, 2);
			}
			/* else: last chunk processed, transmitter will reset, no USB response needed */
		}
	}
}

/**
 * @brief  Abort receiver-side proxy transfer and return to IDLE.
 */
static void ProxyAbort (void)
{
	cfg_active = 0;
	cfg_global_timeout_ms = 0;
	proxy_timeout_ms = 0;
	proxy_retry_count = 0;
	proxy_state = PROXY_IDLE;
}

/**
 * @brief  Receiver-side proxy config process state machine
 */
static void ProxyConfigProcess (void)
{
	uint8_t nrf_cfg_count = GetNrfCfgCount ();

	switch (proxy_state)
	{
		case PROXY_IDLE:
			if (proxy_pending)
			{
				uint8_t usb_cfg_count;
				uint32_t now_ms;

				proxy_pending = 0;
				proxy_report_id = proxy_usb_buf[0];
				proxy_usb_chunk = proxy_usb_buf[1];
				proxy_nrf_sub = 0;
				proxy_retry_count = 0;
				usb_cfg_count = GetUsbCfgCount ();

				/* Ignore malformed USB config packets. */
				if ((proxy_report_id != REPORT_ID_CONFIG_IN && proxy_report_id != REPORT_ID_CONFIG_OUT) ||
					proxy_usb_chunk == 0 || proxy_usb_chunk > usb_cfg_count)
				{
					ProxyAbort ();
					break;
				}

				/* Calculate NRF24 chunk numbers */
				uint8_t nrf_first  = 2 * (proxy_usb_chunk - 1) + 1;
				uint8_t nrf_second = nrf_first + 1;
				proxy_need_second = (nrf_second <= nrf_cfg_count) ? 1 : 0;
				proxy_is_last_usb_chunk = (proxy_usb_chunk >= usb_cfg_count) ? 1 : 0;

				now_ms = GetMillis32 ();
				cfg_active = 1;
				cfg_global_timeout_ms = now_ms + NRF24_CFG_GLOBAL_TIMEOUT_MS;
				proxy_timeout_ms = now_ms + NRF24_CFG_TIMEOUT_MS;
				proxy_state = PROXY_SWITCH_TX;
			}
			break;

		case PROXY_SWITCH_TX:
		{
			/* Disable TIM2 to prevent NRF24_Process() from starting
			 * a DMA poll between our IsBusy check and SwitchToTx. */
			NVIC_DisableIRQ (TIM2_IRQn);
			uint8_t busy = NRF24_IsBusy ();
			if (!busy)
			{
				if (NRF24_IsRxMode ())
				{
					NRF24_SwitchToTx ();
				}
			}
			NVIC_EnableIRQ (TIM2_IRQn);

			if (busy)
			{
				if (IsTimeoutElapsed (proxy_timeout_ms))
				{
					ProxyAbort ();
				}
				break;
			}
			proxy_timeout_ms = GetMillis32 () + NRF24_CFG_TIMEOUT_MS;
			proxy_state = PROXY_SEND_NRF;
			break;
		}

		case PROXY_SEND_NRF:
		{
			uint8_t nrf_chunk = (proxy_nrf_sub == 0)
				? (2 * (proxy_usb_chunk - 1) + 1)
				: (2 * (proxy_usb_chunk - 1) + 2);

			uint8_t nrf_pkt[32];
			memset (nrf_pkt, 0, sizeof (nrf_pkt));
			nrf_pkt[0] = proxy_report_id;
			nrf_pkt[1] = nrf_chunk;

			if (proxy_report_id == REPORT_ID_CONFIG_OUT)
			{
				/* Copy data from USB buffer into NRF24 packet */
				uint8_t src_offset = 2 + proxy_nrf_sub * NRF24_CFG_CHUNK_SIZE;
				uint16_t global_offset = (uint16_t)(nrf_chunk - 1) * NRF24_CFG_CHUNK_SIZE;
				uint16_t remain = sizeof (dev_config_t) - global_offset;
				uint8_t copy_len = (remain < NRF24_CFG_CHUNK_SIZE) ? remain : NRF24_CFG_CHUNK_SIZE;
				memcpy (&nrf_pkt[2], &proxy_usb_buf[src_offset], copy_len);
			}

			if (NRF24_Send (nrf_pkt, 32) == 0)
			{
				proxy_timeout_ms = GetMillis32 () + NRF24_CFG_TIMEOUT_MS;
				proxy_state = PROXY_WAIT_TX_DONE;
			}
			else if (IsTimeoutElapsed (proxy_timeout_ms))
			{
				ProxyAbort ();
			}
			break;
		}

		case PROXY_WAIT_TX_DONE:
			if (!NRF24_IsBusy ())
			{
				/* Switch to RX immediately to minimize latency and avoid
				 * missing the transmitter's response (eliminates the
				 * PROXY_SWITCH_RX intermediate state / main-loop cycle). */
				NRF24_SwitchToRx ();
				proxy_timeout_ms = GetMillis32 () + PROXY_RETRY_TIMEOUT_MS;
				proxy_state = PROXY_WAIT_RESPONSE;
			}
			else if (IsTimeoutElapsed (proxy_timeout_ms))
			{
				ProxyAbort ();
			}
			break;

		case PROXY_SWITCH_RX:
			/* Kept for enum completeness; normal flow now bypasses this state. */
			NRF24_SwitchToRx ();
			proxy_timeout_ms = GetMillis32 () + PROXY_RETRY_TIMEOUT_MS;
			proxy_state = PROXY_WAIT_RESPONSE;
			break;

		case PROXY_WAIT_RESPONSE:
		{
			uint8_t rx_buf[32];
			uint8_t rx_len;

			if (NRF24_PeekRxData (rx_buf, &rx_len) == 0)
			{
				if (rx_buf[0] == REPORT_ID_CONFIG_IN || rx_buf[0] == REPORT_ID_CONFIG_OUT)
				{
					NRF24_GetRxData (rx_buf, &rx_len);

					/* Validate NRF chunk number to reject stale/duplicate
					 * responses from retried requests still in RX FIFO. */
					uint8_t expected_chunk = (proxy_nrf_sub == 0)
						? (2 * (proxy_usb_chunk - 1) + 1)
						: (2 * (proxy_usb_chunk - 1) + 2);

					if (rx_buf[1] != expected_chunk)
					{
						/* Wrong chunk — discard and keep waiting */
						break;
					}

					if (proxy_nrf_sub == 0)
					{
						memcpy (proxy_nrf_resp1, rx_buf, 32);

						if (proxy_need_second)
						{
							proxy_nrf_sub = 1;
							proxy_retry_count = 0;
							proxy_timeout_ms = GetMillis32 () + NRF24_CFG_TIMEOUT_MS;
							proxy_state = PROXY_SWITCH_TX;
						}
						else
						{
							ProxySendUsbResponse ();
							ProxyAbort ();
						}
					}
					else
					{
						memcpy (proxy_nrf_resp2, rx_buf, 32);
						ProxySendUsbResponse ();
						ProxyAbort ();
					}
				}
				else
				{
					/* Not a config packet — consume JOY/PARAM to avoid FIFO buildup */
					if (rx_buf[0] == REPORT_ID_JOY || rx_buf[0] == REPORT_ID_PARAM)
					{
						NRF24_GetRxData (rx_buf, &rx_len);
					}
				}
			}

			/* Timeout check */
			if (proxy_state == PROXY_WAIT_RESPONSE && IsTimeoutElapsed (proxy_timeout_ms))
			{
				if (proxy_report_id == REPORT_ID_CONFIG_OUT && proxy_is_last_usb_chunk)
				{
					/*
					 * Last CONFIG_OUT chunk: transmitter saved and reset.
					 * This is expected — the timeout means success.
					 * Reset receiver too so PC configurator sees USB disconnect.
					 */
					NVIC_SystemReset ();
				}
				else if (proxy_retry_count < PROXY_MAX_RETRIES)
				{
					/* No response within 20ms — retry sending the packet */
					proxy_retry_count++;
					proxy_timeout_ms = GetMillis32 () + NRF24_CFG_TIMEOUT_MS;
					proxy_state = PROXY_SWITCH_TX;
				}
				else
				{
					/* Retries exhausted — communication error, abort */
					ProxyAbort ();
				}
			}
			break;
		}
	}
}

/* ========================================================================= */
/*                         PUBLIC API                                         */
/* ========================================================================= */

void NRF24_Config_Process (void)
{
	if (!NRF24_IsEnabled ()) return;

	/* Global 4-second timeout: forcibly abort if config didn't complete */
	if (cfg_active && cfg_global_timeout_ms > 0 && IsTimeoutElapsed (cfg_global_timeout_ms))
	{
		cfg_active = 0;
		cfg_global_timeout_ms = 0;
		cfg_timeout_ms = 0;
		cfg_state = NRF_CFG_IDLE;
		proxy_state = PROXY_IDLE;
		proxy_timeout_ms = 0;
		proxy_pending = 0;
		return;
	}

	if (dev_config.is_rx_mode)
	{
		ProxyConfigProcess ();
	}
	else
	{
		TransmitterConfigProcess ();
	}
}

uint8_t NRF24_Config_IsActive (void) { return cfg_active; }

uint8_t NRF24_Config_IsPending (void) { return proxy_pending; }
