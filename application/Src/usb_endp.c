/**
  ******************************************************************************
  * @file    usb_endp.c
  * @author  MCD Application Team
  * @version V4.1.0
  * @date    26-May-2017
  * @brief   Endpoint routines
  ******************************************************************************
  * @attention
  *
  * <h2><center>&copy; COPYRIGHT(c) 2017 STMicroelectronics</center></h2>
  *
  * Redistribution and use in source and binary forms, with or without modification,
  * are permitted provided that the following conditions are met:
  *   1. Redistributions of source code must retain the above copyright notice,
  *      this list of conditions and the following disclaimer.
  *   2. Redistributions in binary form must reproduce the above copyright notice,
  *      this list of conditions and the following disclaimer in the documentation
  *      and/or other materials provided with the distribution.
  *   3. Neither the name of STMicroelectronics nor the names of its contributors
  *      may be used to endorse or promote products derived from this software
  *      without specific prior written permission.
  *
  * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
  * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
  * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
  * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
  * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
  * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
  * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
  * CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
  * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
  * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
  *
  ******************************************************************************
  */


/* Includes ------------------------------------------------------------------*/

#include "usb_endp.h"
#include "usb_hw.h"
#include "usb_lib.h"
#include "usb_istr.h"
#include "usb_pwr.h"
#include "usb_cdc_conf.h"
#include "simhub.h"
#include "leds.h"
#include "led_effects.h"

#include "config.h"
#include "crc16.h"

/* Private typedef -----------------------------------------------------------*/
/* Private define ------------------------------------------------------------*/
/* Private macro -------------------------------------------------------------*/
/* Private variables ---------------------------------------------------------*/
volatile extern uint8_t bootloader;
volatile extern int32_t joy_millis;
volatile extern int32_t configurator_millis;
volatile extern int64_t encoder_ticks;
volatile extern int64_t adc_ticks;
volatile extern int64_t sensors_ticks;
volatile extern int64_t buttons_ticks;

__IO uint8_t EP1_PrevXferComplete = 1;
__IO uint8_t EP2_PrevXferComplete = 1;
__IO uint8_t EP3_PrevXferComplete = 1;
__IO uint8_t EP4_PrevXferComplete = 1;
__IO uint8_t EP5_PrevXferComplete = 1;

static volatile uint8_t cdcPaused;
static volatile uint8_t cdcReset;

void SH_ResetEndpoint(void)
{
    // Called with EP4 NAKing OUT packets. The main loop owns parser state.
    cdcReset = 1;
}

/* Private function prototypes -----------------------------------------------*/
/* Private functions ---------------------------------------------------------*/

/*******************************************************************************
* Keep one control reply behind an in-flight telemetry report. EP2 OUT
* stays NAK until this reply has entered the IN endpoint.
*******************************************************************************/
static uint8_t pendingReply[64];
static uint8_t pendingLength;

void HID_ResetEndpoint(void)
{
    EP2_PrevXferComplete = 1;
    pendingLength = 0;
}

static void SendConfigReply(uint8_t *data, uint8_t length)
{
    if (USB_CUSTOM_HID_SendReport(2, data, length) != 0) {
        memcpy(pendingReply, data, length);
        pendingLength = length;
    }
}

/*******************************************************************************
* Function Name  : EP2_OUT_Callback.
* Description    : EP2 OUT Callback Routine.
* Input          : None.
* Output         : None.
* Return         : None.
*******************************************************************************/
void EP2_OUT_Callback(void)
{
	static  dev_config_t tmp_dev_config;
	
	uint8_t config_in_cnt;
	uint8_t config_out_cnt;
	uint8_t tmp_buf[64];
	uint8_t hid_buf[64];
	uint16_t size = USB_SIL_Read(EP2_OUT, hid_buf);
	if (!size) {
		SetEPRxValid(ENDP2);
		return;
	}
	uint8_t reportId = hid_buf[0];
	if (reportId == REPORT_ID_PARAM)
	{
		configurator_millis = GetMillis() + 30000;
		SetEPRxStatus(ENDP2, EP_RX_VALID);
		return;
	}
	if (size < 2 || (reportId == REPORT_ID_CONFIG_OUT && size != sizeof(hid_buf))) {
		SetEPRxValid(ENDP2);
		return;
	}
	if (reportId == REPORT_ID_CONFIG_IN || reportId == REPORT_ID_CONFIG_OUT)
	{
		// 2 second delay for joy report
		uint64_t delay = GetMillis() + 2000;
		joy_millis = delay;
		adc_ticks = buttons_ticks = sensors_ticks = encoder_ticks = delay * TICKS_IN_MILLISECOND;
	}
	
	uint8_t cfg_count = sizeof(dev_config_t) / 62;
  uint8_t last_cfg_size = sizeof(dev_config_t) % 62;
	if (last_cfg_size > 0)
	{
		cfg_count++;
	}
	
	switch (reportId)
	{
		case REPORT_ID_CONFIG_IN:
		{
			config_in_cnt = hid_buf[1];			// requested config packet number
			
			if ((config_in_cnt > 0) & (config_in_cnt <= cfg_count))
			{		
				DevConfigGet(&tmp_dev_config);
				
				memset(tmp_buf, 0, sizeof(tmp_buf));
				tmp_buf[0] = REPORT_ID_CONFIG_IN;					
				tmp_buf[1] = config_in_cnt;
				
				if (config_in_cnt == cfg_count && last_cfg_size > 0)
				{
					memcpy(&tmp_buf[2], (uint8_t *) &(tmp_dev_config) + 62*(config_in_cnt-1), last_cfg_size);
				}
				else
				{
					memcpy(&tmp_buf[2], (uint8_t *) &(tmp_dev_config) + 62*(config_in_cnt-1), 62);
				}
				
				SendConfigReply(tmp_buf, 64);
			}
		}
		break;
		
		case REPORT_ID_CONFIG_OUT:
		{
            if (hid_buf[1] > cfg_count) break;
			if (hid_buf[1] == cfg_count && last_cfg_size > 0)
			{
				memcpy((uint8_t *) &(tmp_dev_config) + 62*(hid_buf[1]-1), &hid_buf[2], last_cfg_size);
			}
			else if (hid_buf[1] > 0)
			{
				memcpy((uint8_t *) &(tmp_dev_config) + 62*(hid_buf[1]-1), &hid_buf[2], 62);
			}
			
			if (hid_buf[1] < cfg_count)		// request new packet
			{
				config_out_cnt = hid_buf[1] + 1;
				
				uint8_t tmp_buf[2];
				tmp_buf[0] = REPORT_ID_CONFIG_OUT;
				tmp_buf[1] = config_out_cnt;
				
				SendConfigReply(tmp_buf, 2);
			}
			else // last packet received
			{
				// Check if config version matches
				if ((tmp_dev_config.firmware_version &0xFFF0) != (FIRMWARE_VERSION & 0xFFF0))
				{
					// Report error
					uint8_t tmp_buf[2];
					tmp_buf[0] = REPORT_ID_CONFIG_OUT;
					tmp_buf[1] = 0xFE;
					SendConfigReply(tmp_buf, 2);
					
					// blink LED if firmware version doesnt match
					GPIO_InitTypeDef GPIO_InitStructure;
					GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
					GPIO_InitStructure.GPIO_Speed = GPIO_Speed_10MHz;
					GPIO_InitStructure.GPIO_Pin = GPIO_Pin_13;
					GPIO_Init(GPIOC, &GPIO_InitStructure);
					
					GPIO_InitStructure.GPIO_Pin = GPIO_Pin_12;
					GPIO_Init(GPIOB, &GPIO_InitStructure);
					
					for (uint8_t i=0; i<6; i++) 
					{
						
						GPIOB->ODR ^= GPIO_Pin_12;
						GPIOC->ODR ^=	GPIO_Pin_13;
						Delay_us(200000);
					}
				}
				else
				{
					tmp_dev_config.firmware_version = FIRMWARE_VERSION;
					DevConfigSet(&tmp_dev_config);
					NVIC_SystemReset();
				}		
			}
		}
		break;
			
		case REPORT_ID_FIRMWARE:
		{
			const char tmp_str[] = "bootloader run";

			if (size >= sizeof(tmp_str) && memcmp(tmp_str, &hid_buf[1], sizeof(tmp_str) - 1) == 0)
			{
				bootloader = 1;
			}
		}
		break;

		case REPORT_ID_LED:
		{
			if (size > sizeof(external_led_data_t))
				memcpy(&external_led_data, &hid_buf[1], sizeof(external_led_data_t));
		}
		break;

		default:
			break;
	}

	if (!pendingLength) SetEPRxValid(ENDP2);
 
}


/*******************************************************************************
* Function Name  : EP4_OUT_Callback.
* Description    : EP4 OUT Callback Routine.
* Input          : None.
* Output         : None.
* Return         : None.
*******************************************************************************/
void EP4_OUT_Callback(void)
{
    uint8_t packet[CDC_DATA_SIZE];
    uint16_t length = USB_SIL_Read(CDC_DATA_OUT_ENDP_ADR, packet);
    if (length && length <= sizeof(packet)) SH_ProcessIncomingData(packet, length);
    cdcPaused = SH_BufferFreeSize() < CDC_DATA_SIZE;
    if (!cdcPaused) SetEPRxValid(CDC_DATA_OUT_ENDP_NUM);
}

/*******************************************************************************
* Function Name  : EP1_IN_Callback.
* Description    : EP1 IN Callback Routine.
* Input          : None.
* Output         : None.
* Return         : None.
*******************************************************************************/
void EP1_IN_Callback(void)
{
  EP1_PrevXferComplete = 1;
}

/*******************************************************************************
* Function Name  : EP2_IN_Callback.
* Description    : EP2 IN Callback Routine.
* Input          : None.
* Output         : None.
* Return         : None.
*******************************************************************************/
void EP2_IN_Callback(void)
{
  EP2_PrevXferComplete = 1;
  if (pendingLength) {
      USB_CUSTOM_HID_SendReport(2, pendingReply, pendingLength);
      pendingLength = 0;
      SetEPRxValid(ENDP2);
  }
}
/*******************************************************************************
* Function Name  : EP4_IN_Callback.
* Description    : EP4 IN Callback Routine.
* Input          : None.
* Output         : None.
* Return         : None.
*******************************************************************************/
void EP5_IN_Callback(void)
{
  EP5_PrevXferComplete = 1;
}

/*******************************************************************************
* Function Name  : SH_ProcessEndpData.
* Description    : SH Process Endp Data.
* Input          : None.
* Output         : None.
* Return         : None.
*******************************************************************************/
void SH_ProcessEndpData(void)
{
    if (cdcReset) {
        cdcReset = 0;
        SH_Init();
        cdcPaused = 1;
    }
    // While paused EP4 is NAKing OUT packets. Only rearm it once.
    if (cdcPaused && SH_BufferFreeSize() >= CDC_DATA_SIZE)
    {
        cdcPaused = 0;
        SetEPRxValid(CDC_DATA_OUT_ENDP_NUM);
    }
}

/*******************************************************************************
* Function Name  : USB_CUSTOM_HID_SendReport.
* Description    : 
* Input          : None.
* Output         : None.
* Return         : 0 if success otherwise -1.
*******************************************************************************/
int8_t USB_CUSTOM_HID_SendReport(uint8_t EP_num, uint8_t * data, uint8_t length)
{
	if ((EP_num == 1) && (EP1_PrevXferComplete) && (bDeviceState == CONFIGURED))
	{
			USB_SIL_Write(EP1_IN, data, length);
			EP1_PrevXferComplete = 0;
			SetEPTxValid(ENDP1);
			return 0;
	}
	else if ((EP_num == 2) && (EP2_PrevXferComplete) && (bDeviceState == CONFIGURED))
	{
			USB_SIL_Write(EP2_IN, data, length);
			EP2_PrevXferComplete = 0;
			SetEPTxValid(ENDP2);
			return 0;
	}
	return -1;
}

/*******************************************************************************
* Function Name  : Send DATA .
* Description    : send the data received from the STM32 to the PC through USB
* Input          : None.
* Output         : None.
* Return         : 0 if success otherwise -1.			// sdelal kak sverhu. ebanii v rot nahuia -1 vmesto 1 vo vremia success
*******************************************************************************/
int8_t CDC_Send_DATA (uint8_t *ptrBuffer, uint8_t send_length)
{
  /*if max buffer is Not reached*/
  if(EP5_PrevXferComplete && bDeviceState == CONFIGURED && send_length < CDC_DATA_SIZE)     
  {
    /* send  packet*/
		USB_SIL_Write(CDC_DATA_IN_ENDP_ADR, (unsigned char*)ptrBuffer, send_length);
		// should be in this order
		EP5_PrevXferComplete = 0;
		SetEPTxValid(CDC_DATA_IN_ENDP_NUM);
  }
  else
  {
    return 0;
  }
  return -1;
}

/*******************************************************************************
* Function Name  : Is Ready To Send DATA .
* Description    : Checking the port for readiness to send files.
* Input          : None.
* Output         : None.
* Return         : 1 if success otherwise 0.
*******************************************************************************/
uint8_t CDC_IsReadeToSend()
{
	return EP5_PrevXferComplete;
}
/************************ (C) COPYRIGHT STMicroelectronics *****END OF FILE****/
