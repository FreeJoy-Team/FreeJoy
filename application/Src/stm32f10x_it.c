/**
 ******************************************************************************
 * @file    Project/STM32F10x_StdPeriph_Template/stm32f10x_it.c
 * @author  MCD Application Team
 * @version V3.5.0
 * @date    08-April-2011
 * @brief   Main Interrupt Service Routines.
 *          This file provides template for all exceptions handler and
 *          peripherals interrupt service routine.
 ******************************************************************************
 * @attention
 *
 * THE PRESENT FIRMWARE WHICH IS FOR GUIDANCE ONLY AIMS AT PROVIDING CUSTOMERS
 * WITH CODING INFORMATION REGARDING THEIR PRODUCTS IN ORDER FOR THEM TO SAVE
 * TIME. AS A RESULT, STMICROELECTRONICS SHALL NOT BE HELD LIABLE FOR ANY
 * DIRECT, INDIRECT OR CONSEQUENTIAL DAMAGES WITH RESPECT TO ANY CLAIMS ARISING
 * FROM THE CONTENT OF SUCH FIRMWARE AND/OR THE USE MADE BY CUSTOMERS OF THE
 * CODING INFORMATION CONTAINED HEREIN IN CONNECTION WITH THEIR PRODUCTS.
 *
 * <h2><center>&copy; COPYRIGHT 2011 STMicroelectronics</center></h2>
 ******************************************************************************
 */

/* Includes ------------------------------------------------------------------*/
#include "stm32f10x_it.h"
#include <string.h>
#include "stm32f10x_usart.h"

#include "ads1115.h"
#include "analog.h"
#include "as5048a.h"
#include "as5600.h"
#include "config.h"
#include "encoders.h"
#include "mcp320x.h"
#include "mlx90363.h"
#include "mlx90393.h"
#include "nrf24_config.h"
#include "nrf24l01.h"
#include "periphery.h"
#include "tle5011.h"
#include "tle5012.h"
#include "uart.h"
#include "usb_istr.h"
#include "usb_lib.h"

/** @addtogroup STM32F10x_StdPeriph_Template
 * @{
 */

/* Private typedef -----------------------------------------------------------*/
/* Private define ------------------------------------------------------------*/
/* Private macro -------------------------------------------------------------*/

#define ADC_PERIOD_TICKS	 4 // 1 tick = 500us
#define SENSORS_PERIOD_TICKS 4
// #define BUTTONS_PERIOD_TICKS
// 4 #define ENCODERS_PERIOD_TICKS
// 1
#define UART_PERIOD_TICKS  20
#define NRF24_PERIOD_TICKS 20 // 10ms

#define PARAMS_PERIOD_MS 1000

/* Private variables ---------------------------------------------------------*/

static joy_report_t joy_report;
static params_report_t params_report;
static uint8_t uart_message_code = 0;
static uart_report_t uart_report;

/* NRF24 configurator TX queue */
#define NRF24_CFG_CHUNK_DATA_SIZE 30 /* 32 - 2 header bytes */
static uint8_t nrf24_cfg_pending = 0;  /* 1 = data waiting to be sent */
static uint8_t nrf24_cfg_chunk   = 0;  /* current chunk index (0,1,2) */
static uint8_t nrf24_cfg_total   = 0;  /* total chunks count          */
static uint8_t nrf24_cfg_snapshot[sizeof (params_report_t)];

/* NRF24 configurator RX reassembly buffer */
static uint8_t nrf24_cfg_rx_buf[sizeof (params_report_t)];
static uint8_t nrf24_cfg_rx_got = 0; /* bitmask of received chunks (bits 0,1,2) */

volatile int32_t millis = 0;
volatile int32_t joy_millis = 0;
volatile int32_t configurator_millis = 0;
volatile int64_t encoder_ticks = 0;
volatile int64_t adc_ticks = 0;
volatile int64_t sensors_ticks = 1;
volatile int64_t buttons_ticks = 0;
volatile int64_t uart_ticks = 0;
volatile int64_t nrf24_ticks = 0;
volatile int status = 0;
extern dev_config_t dev_config;

/* Private function prototypes -----------------------------------------------*/
/* Private functions ---------------------------------------------------------*/

/******************************************************************************/
/*            Cortex-M3 Processor Exceptions Handlers                         */
/******************************************************************************/

/**
 * @brief  This function handles NMI exception.
 * @param  None
 * @retval None
 */
void NMI_Handler (void) {}

/**
 * @brief  This function handles Hard Fault exception.
 * @param  None
 * @retval None
 */
void HardFault_Handler (void)
{
	/* Go to infinite loop when Hard Fault exception occurs */
	while (1)
	{
	}
}

/**
 * @brief  This function handles Memory Manage exception.
 * @param  None
 * @retval None
 */
void MemManage_Handler (void)
{
	/* Go to infinite loop when Memory Manage exception occurs */
	while (1)
	{
	}
}

/**
 * @brief  This function handles Bus Fault exception.
 * @param  None
 * @retval None
 */
void BusFault_Handler (void)
{
	/* Go to infinite loop when Bus Fault exception occurs */
	while (1)
	{
	}
}

/**
 * @brief  This function handles Usage Fault exception.
 * @param  None
 * @retval None
 */
void UsageFault_Handler (void)
{
	/* Go to infinite loop when Usage Fault exception occurs */
	while (1)
	{
	}
}

/**
 * @brief  This function handles SVCall exception.
 * @param  None
 * @retval None
 */
void SVC_Handler (void) {}

/**
 * @brief  This function handles Debug Monitor exception.
 * @param  None
 * @retval None
 */
void DebugMon_Handler (void) {}

/**
 * @brief  This function handles PendSVC exception.
 * @param  None
 * @retval None
 */
void PendSV_Handler (void) {}

/**
 * @brief  This function handles SysTick Handler.
 * @param  None
 * @retval None
 */
void SysTick_Handler (void)
{
	if (TimingDelay != 0x00)
	{
		TimingDelay--;
	}
}

/******************************************************************************/
/*                 STM32F10x Peripherals Interrupt Handlers                   */
/*  Add here the Interrupt Handler for the used peripheral(s) (PPP), for the  */
/*  available peripheral interrupt handler's name please refer to the startup */
/*  file (startup_stm32f10x_xx.s).                                            */
/******************************************************************************/
volatile uint32_t joyStartSend = 0;
volatile uint32_t paramsStartSend = 0;
volatile uint32_t paramsReceiv = 0;
volatile uint32_t paramsSent = 0;
volatile uint32_t joyReceiv = 0;
volatile uint32_t chunk1 = 0;
volatile uint32_t chunk2 = 0;
volatile uint32_t chunk3 = 0;
volatile uint32_t chunk_busy = 0;
uint8_t nrf24_joy_pos = 0;
void TIM2_IRQHandler (void)
{
	uint8_t report_buf[64];
	uint8_t joy_report_buf[64];
	uint8_t pos = 0;
	//uint8_t nrf24_joy_pos = 0;
	app_config_t tmp_app_config;

	if (TIM_GetITStatus (TIM2, TIM_IT_Update))
	{
		TIM_ClearITPendingBit (TIM2, TIM_IT_Update);

		Ticks++;
		millis = GetMillis ();

		AppConfigGet (&tmp_app_config);

		if (dev_config.is_rx_mode)
		{
			// ---------------------------------------------------------
			// NRF24 processing at the end of tick to prevent DMA conflicts
			// ---------------------------------------------------------

			// nRF24L01 state machine processing (always runs)
			NRF24_Process ();

			// Skip normal RX processing if config proxy is active
			if (NRF24_Config_IsActive ())
			{
				return;
			}

			// // TEMP мб новый репорт ид?
			// if (!NRF24_IsTransmitterConnected() && millis - joy_millis >= dev_config.exchange_period_ms) 
			// {
			// 	joy_millis = millis;
			// 	//uint8_t usb_buf[64]; // не создавать, юзать реп баф?
			// 	static uint8_t report = 0;

			// 	report_buf[0] = REPORT_ID_PARAM;
			// 	memset(&params_report, 0, sizeof (params_report_t));
			// 	params_report.firmware_version = dev_config.firmware_version;

			// 	if (report == 0)
			// 	{
			// 		report_buf[1] = 0;
			// 		memcpy (&report_buf[2], (uint8_t *)&(params_report), 60);
			// 	}
			// 	else
			// 	{
			// 		report_buf[1] = 1;
			// 		memcpy (&report_buf[2], (uint8_t *)&(params_report) + 60, sizeof (params_report_t) - 60);
			// 	}

			// 	// send params report via USB
			// 	if (USB_CUSTOM_HID_SendReport (2, report_buf, 64) == 0)
			// 	{
			// 		report = !report;
			// 	}
			// }

			// Check for available data as often as possible (every tick)
			if (!NRF24_IsRxMode () && !NRF24_IsBusy ())
			{
				NRF24_SwitchToRx ();
				chunk1++;
			}

			if (NRF24_IsEnabled () && NRF24_IsRxMode ())
			{
				chunk2++;
				chunk_busy = NRF24_IsBusy ();
				uint8_t rx_len = 0;
				if (NRF24_PeekRxData (report_buf, &rx_len) == 0)
				{
					chunk3++;
					if (report_buf[0] == REPORT_ID_JOY)
					{
						if (NRF24_GetRxData (report_buf, &rx_len) == 0) {
							joyReceiv++;
							NRF24_UpdateTransmitterActivity ();
							// forward joystick data to USB
							USB_CUSTOM_HID_SendReport (1, report_buf, 6); // lenght
						}
					}
					else if (report_buf[0] == REPORT_ID_PARAM)
					{
						if (NRF24_GetRxData (report_buf, &rx_len) == 0) {
							paramsReceiv++;
							NRF24_UpdateTransmitterActivity ();
							// configurator chunk: report_buf[1] = chunk index, data starts at [2]
							uint8_t chunk_idx = report_buf[1];
							
							if (chunk_idx < 3)
							{
								uint16_t offset = (uint16_t)chunk_idx * NRF24_CFG_CHUNK_DATA_SIZE;
								uint16_t remain = sizeof (params_report_t) - offset;
								uint8_t copy_len =
									(remain < NRF24_CFG_CHUNK_DATA_SIZE) ? remain : NRF24_CFG_CHUNK_DATA_SIZE;
								memcpy (&nrf24_cfg_rx_buf[offset], &report_buf[2], copy_len);
								nrf24_cfg_rx_got |= (1 << chunk_idx);

								// chunks 0+1 received -> send USB packet 1 (sub-report 0, 60 bytes)
								if ((nrf24_cfg_rx_got & 0x03) == 0x03)
								{
									//uint8_t usb_buf[64];// не создавать, юзать реп баф?
									report_buf[0] = REPORT_ID_PARAM;
									report_buf[1] = 0;
									memcpy (&report_buf[2], &nrf24_cfg_rx_buf[0], 60);
									USB_CUSTOM_HID_SendReport (2, report_buf, 64);
									paramsSent++;
									nrf24_cfg_rx_got &= ~0x03; // clear bits 0,1
								}

								// chunk 2 received -> send USB packet 2 (sub-report 1, remaining bytes)
								if (nrf24_cfg_rx_got & 0x04)
								{
									//uint8_t usb_buf[64];// не создавать, юзать реп баф?
									memset (report_buf, 0, sizeof (report_buf));
									report_buf[0] = REPORT_ID_PARAM;
									report_buf[1] = 1;
									memcpy (&report_buf[2], &nrf24_cfg_rx_buf[60],
										sizeof (params_report_t) - 60);
									USB_CUSTOM_HID_SendReport (2, report_buf, 64);
									paramsSent++;
									nrf24_cfg_rx_got &= ~0x04; // clear bit 2
								}
							}
						}
					}
				}
			}
			
			// Send ping (REPORT_ID_PARAM) periodically.
			// Skip if config proxy is pending or active to prevent TX race condition.
			static int32_t last_param_tx_millis = 0;
			if (NRF24_IsEnabled () && !NRF24_IsBusy () && !NRF24_Config_IsPending () && !NRF24_Config_IsActive ())
			{
				if (configurator_millis > millis && millis - last_param_tx_millis > PARAMS_PERIOD_MS)
				{
					last_param_tx_millis = millis;
					NRF24_SwitchToTx ();
					uint8_t param = REPORT_ID_PARAM;
					NRF24_Send (&param, 1);
				}
			}
			return;
		}

		// check if it is time to send joystick data
		if (millis - joy_millis >= dev_config.exchange_period_ms)
		{
			joy_millis = millis;

			// getting fresh data to joystick report buffer
			ButtonsGet (joy_report.button_data, params_report.log_button_data, params_report.phy_button_data,
						&params_report.shift_button_data);
			AnalogGet (joy_report.axis_data, NULL, params_report.raw_axis_data);
			POVsGet (joy_report.pov_data);

			// fill joystick report buffer
			report_buf[pos++] = REPORT_ID_JOY;
			if (tmp_app_config.buttons_cnt > 0)
			{
				memcpy (&report_buf[pos], joy_report.button_data, MAX_BUTTONS_NUM / 8);
				pos += (tmp_app_config.buttons_cnt - 1) / 8 + 1;
			}
			for (uint8_t i = 0; i < MAX_AXIS_NUM; i++)
			{
				if (tmp_app_config.axis & (1 << i))
				{
					report_buf[pos++] = (uint8_t)(joy_report.axis_data[i] & 0xFF);
					report_buf[pos++] = (uint8_t)(joy_report.axis_data[i] >> 8);
				}
			}
			for (uint8_t i = 0; i < MAX_POVS_NUM; i++)
			{
				if (tmp_app_config.pov & (1 << i))
				{
					report_buf[pos++] = joy_report.pov_data[i];
				}
			}
			// send joystick report
			USB_CUSTOM_HID_SendReport (1, report_buf, pos);
			memcpy(joy_report_buf, report_buf, 64); // temp test

			// nRF24L01 wireless transmit (blocked during config transfer)
			if (NRF24_IsEnabled () && Ticks - nrf24_ticks >= NRF24_PERIOD_TICKS)
			{
				nrf24_ticks = Ticks;
				nrf24_joy_pos = pos;
			}

			// fill params report buffer
			if (configurator_millis > millis)
			{
				static uint8_t report = 0;
				report_buf[0] = REPORT_ID_PARAM;
				params_report.firmware_version = FIRMWARE_VERSION;
				memcpy (params_report.axis_data, joy_report.axis_data, sizeof (params_report.axis_data));

				// report size 62 for compatible with nrf24
				if (report == 0)
				{
					report_buf[1] = 0;
					memcpy (&report_buf[2], (uint8_t *)&(params_report), 60);
				}
				else
				{
					report_buf[1] = 1;
					memcpy (&report_buf[2], (uint8_t *)&(params_report) + 60, sizeof (params_report_t) - 60);
				}

				// send params report via USB
				if (USB_CUSTOM_HID_SendReport (2, report_buf, 64) == 0)
				{
					report = !report;
				}

				// prepare NRF24 configurator snapshot (once, when no pending chunks)
				if (NRF24_IsEnabled() && !nrf24_cfg_pending)
				{
					memcpy (nrf24_cfg_snapshot, (uint8_t *)&params_report, sizeof (params_report_t));
					nrf24_cfg_chunk = 0;
					nrf24_cfg_total = (sizeof (params_report_t) + NRF24_CFG_CHUNK_DATA_SIZE - 1) / NRF24_CFG_CHUNK_DATA_SIZE;
					nrf24_cfg_pending = 1;
				}
			}
		}

		if (tmp_app_config.uart_tx_used && Ticks - uart_ticks >= UART_PERIOD_TICKS) // UART transmit
		{
			uart_ticks = Ticks;

			AnalogGet (uart_report.axis_data, NULL, NULL);

			uart_report.header = 'H';
			uart_report.separator = '-';
			uart_report.message_code = uart_message_code;

			ButtonsGet (joy_report.button_data, NULL, NULL, NULL);
			memcpy ((uint8_t *)&uart_report.buttons_data, joy_report.button_data, MAX_BUTTONS_NUM / 8);

			uart_report.crc = gen_crc16 ((uint8_t *)&uart_report, sizeof (uart_report) - 2);

			UART_WriteNonBlocking ((uint8_t *)&uart_report, sizeof (uart_report));

			uart_message_code++;
		}

		// digital inputs polling
		if (Ticks - buttons_ticks >= dev_config.button_polling_interval_ticks)
		{
			buttons_ticks = Ticks;
			ButtonsReadPhysical (&dev_config, raw_buttons_data);
		}
		if (Ticks - encoder_ticks >= dev_config.encoder_polling_interval_ticks)
		{
			encoder_ticks = Ticks;
			EncoderProcess (logical_buttons_state, &dev_config);
		}

		// Internal ADC conversion
		if (Ticks - adc_ticks >= ADC_PERIOD_TICKS)
		{
			adc_ticks = Ticks;

			AxesProcess (&dev_config); // process axis only once for one data reading

			// Disable periphery before ADC conversion
			RCC_APB2PeriphClockCmd (RCC_APB2Periph_SPI1, DISABLE);
			RCC_APB1PeriphClockCmd (RCC_APB1Periph_I2C2 | RCC_APB1Periph_TIM4, DISABLE);
			RCC_APB2PeriphClockCmd (RCC_APB2Periph_GPIOB | RCC_APB2Periph_GPIOC, DISABLE);

			if (tmp_app_config.rgb_cnt == 0 && tmp_app_config.fast_encoder_cnt == 0)
			{
				RCC_APB2PeriphClockCmd (RCC_APB2Periph_TIM1, DISABLE);
			}
			if (tmp_app_config.rgb_cnt == 0 && tmp_app_config.pwm_cnt == 0)
			{
				RCC_APB1PeriphClockCmd (RCC_APB1Periph_TIM3, DISABLE);
			}

			// ADC measurement
			ADC_Conversion ();

			// Enable periphery after ADC conversion
			RCC_APB2PeriphClockCmd (RCC_APB2Periph_SPI1, ENABLE);
			RCC_APB1PeriphClockCmd (RCC_APB1Periph_I2C2 | RCC_APB1Periph_TIM3 | RCC_APB1Periph_TIM4, ENABLE);
			RCC_APB2PeriphClockCmd (RCC_APB2Periph_GPIOB | RCC_APB2Periph_GPIOC | RCC_APB2Periph_TIM1, ENABLE);
		}
		// External sensors data receiption
		if (Ticks - sensors_ticks >= SENSORS_PERIOD_TICKS &&
			Ticks > adc_ticks + 1) // prevent ADC and sensors reading during same ms
		{
			sensors_ticks = Ticks;

			// start SPI sensors
			for (uint8_t i = 0; i < MAX_AXIS_NUM; i++)
			{
				if (sensors[i].source >= 0 && sensors[i].tx_complete && sensors[i].rx_complete)
				{
					if (sensors[i].type == TLE5011)
					{
						TLE5011_StartDMA (&sensors[i]);
						break;
					}
					else if (sensors[i].type == TLE5012)
					{
						TLE5012_StartDMA (&sensors[i]);
						break;
					}
					else if (sensors[i].type == MCP3201 || sensors[i].type == MCP3202 || sensors[i].type == MCP3204 ||
							 sensors[i].type == MCP3208)
					{
						MCP320x_StartDMA (&sensors[i], 0);
						break;
					}
					else if (sensors[i].type == MLX90363)
					{
						MLX90363_StartDMA (&sensors[i]);
						break;
					}
					else if (sensors[i].type == MLX90393_SPI)
					{
						MLX90393_StartDMA (MLX_SPI, &sensors[i]);
						break;
					}
					else if (sensors[i].type == AS5048A_SPI)
					{
						AS5048A_StartDMA (&sensors[i]);
						break;
					}
				}
			}
			// start I2C sensors
			for (uint8_t i = 0; i < MAX_AXIS_NUM; i++)
			{
				if (sensors[i].source == (pin_t)SOURCE_I2C && sensors[i].rx_complete && sensors[i].tx_complete)
				{
					if (sensors[i].type == AS5600)
					{
						status = AS5600_StartDMA (&sensors[i]);
						if (status != 0)
							continue;
						else
							break;
					}
					else if (sensors[i].type == ADS1115)
					{
						status = ADS1115_StartDMA (&sensors[i], sensors[i].curr_channel);
						if (status != 0)
							continue;
						else
							break;
					}
				}
			}
		}

		// ---------------------------------------------------------
		// NRF24 processing at the end of tick to prevent DMA conflicts
		// ---------------------------------------------------------
		if (nrf24_joy_pos > 0 && !NRF24_IsBusy () && !NRF24_Config_IsActive ())
		{
			if (NRF24_IsRxMode ())
			{
				NRF24_SwitchToTx ();
			}
			NRF24_Send (joy_report_buf, nrf24_joy_pos); // test report_buf
			nrf24_joy_pos = 0;
			joyStartSend++;
		}
		// NRF24: send configurator chunks in free time (joystick has priority)
		else if (nrf24_cfg_pending && NRF24_IsEnabled () && !NRF24_IsBusy () && !NRF24_Config_IsActive ())
		{
			uint8_t cfg_pkt[NRF24_MAX_PAYLOAD];
			uint16_t offset = (uint16_t)nrf24_cfg_chunk * NRF24_CFG_CHUNK_DATA_SIZE;
			uint16_t remain = sizeof (params_report_t) - offset;
			uint8_t copy_len = (remain < NRF24_CFG_CHUNK_DATA_SIZE) ? remain : NRF24_CFG_CHUNK_DATA_SIZE;

			memset (cfg_pkt, 0, sizeof (cfg_pkt));
			cfg_pkt[0] = REPORT_ID_PARAM;
			cfg_pkt[1] = nrf24_cfg_chunk;
			memcpy (&cfg_pkt[2], &nrf24_cfg_snapshot[offset], copy_len);

			if (NRF24_IsRxMode ())
			{
				NRF24_SwitchToTx ();
			}

			if (NRF24_Send (cfg_pkt, sizeof (cfg_pkt)) == 0)
			{
				paramsStartSend++;
				nrf24_cfg_chunk++;
				if (nrf24_cfg_chunk >= nrf24_cfg_total)
				{
					nrf24_cfg_pending = 0;
				}
			}
		}
		else if (!nrf24_cfg_pending && NRF24_IsEnabled () && !NRF24_IsBusy () && !NRF24_Config_IsActive ())
		{
			// NRF24: Switch to RX mode during idle time
			if (!NRF24_IsRxMode ())
			{
				NRF24_SwitchToRx ();
			}
		}

		// nRF24L01 state machine processing (runs every TIM2 tick)
		NRF24_Process ();
	}
}

// SPI Rx Complete
void DMA1_Channel2_IRQHandler (void)
{
	uint8_t i = 0;

	if (DMA_GetITStatus (DMA1_IT_TC2))
	{
		DMA_ClearITPendingBit (DMA1_IT_TC2);
		DMA_Cmd (DMA1_Channel2, DISABLE);

		// wait SPI transfer to end
		while (SPI1->SR & SPI_SR_BSY);

		// nRF24L01 SPI transfer complete
		if (NRF24_IsSpiActive ())
		{
			NRF24_HandleDmaRxComplete ();
			return;
		}

		// searching for active sensor
		for (i = 0; i < MAX_AXIS_NUM; i++)
		{
			if (sensors[i].source >= 0 && !sensors[i].rx_complete) break;
		}
		// Close connection to the sensor
		if (i < MAX_AXIS_NUM)
		{
			if (sensors[i].type == TLE5011)
			{
				TLE5011_StopDMA (&sensors[i++]);
			}
			else if (sensors[i].type == TLE5012)
			{
				TLE5012_StopDMA (&sensors[i++]);
			}
			else if (sensors[i].type == MCP3201)
			{
				MCP320x_StopDMA (&sensors[i++]);
			}
			else if (sensors[i].type == MCP3202)
			{
				MCP320x_StopDMA (&sensors[i]);
				// get data from next channel
				if (sensors[i].curr_channel < 1)
				{
					MCP320x_StartDMA (&sensors[i], sensors[i].curr_channel + 1);
					return;
				}
				i++;
			}
			else if (sensors[i].type == MCP3204)
			{
				MCP320x_StopDMA (&sensors[i]);
				// get data from next channel
				if (sensors[i].curr_channel < 3)
				{
					MCP320x_StartDMA (&sensors[i], sensors[i].curr_channel + 1);
					return;
				}
				i++;
			}
			else if (sensors[i].type == MCP3208)
			{
				MCP320x_StopDMA (&sensors[i]);
				// get data from next channel
				if (sensors[i].curr_channel < 7)
				{
					MCP320x_StartDMA (&sensors[i], sensors[i].curr_channel + 1);
					return;
				}
				i++;
			}
			else if (sensors[i].type == MLX90363)
			{
				MLX90363_StopDMA (&sensors[i++]);
			}
			else if (sensors[i].type == MLX90393_SPI)
			{
				MLX90393_StopDMA (&sensors[i++]);
			}
			else if (sensors[i].type == AS5048A_SPI)
			{
				AS5048A_StopDMA (&sensors[i++]);
			}
		}

		// Process next sensor
		for (; i < MAX_AXIS_NUM; i++)
		{
			if (sensors[i].source >= 0 && sensors[i].rx_complete && sensors[i].tx_complete)
			{
				if (sensors[i].type == TLE5011)
				{
					TLE5011_StartDMA (&sensors[i]);
					return;
				}
				else if (sensors[i].type == TLE5012)
				{
					TLE5012_StartDMA (&sensors[i]);
					return;
				}
				else if (sensors[i].type == MCP3201 || sensors[i].type == MCP3202 || sensors[i].type == MCP3204 ||
						 sensors[i].type == MCP3208)
				{
					MCP320x_StartDMA (&sensors[i], 0);
					return;
				}
				else if (sensors[i].type == MLX90363)
				{
					MLX90363_StartDMA (&sensors[i]);
					return;
				}
				else if (sensors[i].type == MLX90393_SPI)
				{
					MLX90393_StartDMA (MLX_SPI, &sensors[i]);
					return;
				}
				else if (sensors[i].type == AS5048A_SPI)
				{
					AS5048A_StartDMA (&sensors[i]);
					return;
				}
			}
		}
	}
}

// SPI Tx Complete
void DMA1_Channel3_IRQHandler (void)
{
	uint8_t i = 0;

	if (DMA_GetITStatus (DMA1_IT_TC3))
	{
		DMA_ClearITPendingBit (DMA1_IT_TC3);
		DMA_Cmd (DMA1_Channel3, DISABLE);

		// wait SPI transfer to end
		while (!(SPI1->SR & SPI_SR_TXE));
		while (SPI1->SR & SPI_SR_BSY);

		// nRF24L01 SPI TX complete — handled in RX complete ISR
		if (NRF24_IsSpiActive ())
		{
			return;
		}

		// searching for active sensor
		for (i = 0; i < MAX_AXIS_NUM; i++)
		{
			if (sensors[i].source >= 0 && !sensors[i].tx_complete)
			{
				sensors[i].tx_complete = 1;
				sensors[i].rx_complete = 0;
				if (sensors[i].type == TLE5011)
				{
					SPI_HalfDuplex_Receive (&sensors[i].data[2], 6, TLE5011_SPI_MODE);
				}
				if (sensors[i].type == TLE5012)
				{
					// switch MOSI back to open-drain
					GPIO_InitTypeDef GPIO_InitStructure;
					GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
					GPIO_InitStructure.GPIO_Pin = GPIO_Pin_5;
					GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IN_FLOATING;
					GPIO_Init (GPIOB, &GPIO_InitStructure);

					SPI_HalfDuplex_Receive (&sensors[i].data[2], 4, TLE5012_SPI_MODE);
				}
				break;
			}
		}
	}
}

// I2C Tx Complete (used for ADS1115 mux setting operation)
void DMA1_Channel4_IRQHandler (void)
{
	uint8_t i = 0;
	uint32_t ticks = I2C_TIMEOUT;

	if (DMA_GetFlagStatus (DMA1_FLAG_TC4))
	{
		// Clear transmission complete flag
		DMA_ClearFlag (DMA1_FLAG_TC4);

		I2C_DMACmd (I2C2, DISABLE);
		DMA_Cmd (DMA1_Channel4, DISABLE);

		// EV8_2: Wait until BTF is set before programming the STOP
		while (((I2C2->SR1 & 0x00004) != 0x000004) && --ticks)
		{
			;
		}
		if (ticks == 0)
		{
			sensors[i].tx_complete = 1;
			sensors[i].rx_complete = 1;
			return;
		}
		ticks = I2C_TIMEOUT;

		// Program the STOP
		I2C_GenerateSTOP (I2C2, ENABLE);

		/* Make sure that the STOP bit is cleared by Hardware */
		while ((I2C2->CR1 & 0x200) == 0x200 && --ticks);
		if (ticks == 0)
		{
			sensors[i].tx_complete = 1;
			sensors[i].rx_complete = 1;
			return;
		}

		for (i = 0; i < MAX_AXIS_NUM; i++)
		{
			// searching for active sensor
			if (sensors[i].source == (pin_t)SOURCE_I2C && !sensors[i].tx_complete)
			{
				sensors[i++].tx_complete = 1; // TODO: check sensor disconnection
				break;
			}
		}

		// start processing for next I2C sensor
		for (; i < MAX_AXIS_NUM; i++)
		{
			if (sensors[i].source == (pin_t)SOURCE_I2C && sensors[i].rx_complete && sensors[i].tx_complete)
			{
				if (sensors[i].type == AS5600)
				{
					status = AS5600_StartDMA (&sensors[i]);
					if (status != 0)
						continue;
					else
						break;
				}
				else if (sensors[i].type == ADS1115)
				{
					status = ADS1115_StartDMA (&sensors[i], sensors[i].curr_channel);
					if (status != 0)
						continue;
					else
						break;
				}
			}
		}
	}
}

// I2C Rx Complete
void DMA1_Channel5_IRQHandler (void)
{
	uint8_t i = 0;
	uint32_t ticks = I2C_TIMEOUT;

	if (DMA_GetFlagStatus (DMA1_FLAG_TC5))
	{
		// Clear transmission complete flag
		DMA_ClearFlag (DMA1_FLAG_TC5);

		I2C_DMACmd (I2C2, DISABLE);
		DMA_Cmd (DMA1_Channel5, DISABLE);

		I2C_GenerateSTOP (I2C2, ENABLE);

		while ((I2C2->CR1 & 0x200) == 0x200 && --ticks);
		if (ticks == 0)
		{
			sensors[i].tx_complete = 1;
			sensors[i].rx_complete = 1;
			return;
		}

		for (i = 0; i < MAX_AXIS_NUM; i++)
		{
			// searching for active sensor
			if (sensors[i].source == (pin_t)SOURCE_I2C && !sensors[i].rx_complete)
			{
				sensors[i].ok_cnt++;
				sensors[i].rx_complete = 1;

				if (sensors[i].type == ADS1115)
				{
					// set mux to next channel
					uint8_t channel = (sensors[i].curr_channel < 3) ? (sensors[i].curr_channel + 1) : 0;
					status = ADS1115_SetMuxDMA (&sensors[i], channel);
				}
			}
		}
	}
}

// I2C error
void I2C2_ER_IRQHandler (void)
{
	__IO uint32_t SR1Register = 0;

	/* Read the I2C2 status register */
	SR1Register = I2C2->SR1;
	/* If AF = 1 */
	if ((SR1Register & 0x0400) == 0x0400)
	{
		I2C2->SR1 &= 0xFBFF;
		SR1Register = 0;
	}
	/* If ARLO = 1 */
	if ((SR1Register & 0x0200) == 0x0200)
	{
		I2C2->SR1 &= 0xFBFF;
		SR1Register = 0;
	}
	/* If BERR = 1 */
	if ((SR1Register & 0x0100) == 0x0100)
	{
		I2C2->SR1 &= 0xFEFF;
		SR1Register = 0;
	}

	/* If OVR = 1 */
	if ((SR1Register & 0x0800) == 0x0800)
	{
		I2C2->SR1 &= 0xF7FF;
		SR1Register = 0;
	}

	// Reset I2C
	I2C2->CR1 |= I2C_CR1_SWRST;
	I2C2->CR1 &= ~I2C_CR1_SWRST;
	I2C_Start ();
}

/**
 * @brief This function handles USB low priority or CAN RX0 interrupts.
 */
void USB_LP_CAN1_RX0_IRQHandler (void) { USB_Istr (); }

/**
 * @}
 */

/******************* (C) COPYRIGHT 2011 STMicroelectronics *****END OF FILE****/
