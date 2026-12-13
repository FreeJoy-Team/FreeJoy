/**
  ******************************************************************************
  * @file           : simhub.h
  * @brief          : Header for simhub.c file.
  ******************************************************************************
  */
	
	/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __CDC_DATA_HANDLER_H__
#define __CDC_DATA_HANDLER_H__

#include "common_types.h"

void SH_Init(void);
uint8_t SH_BufferFreeSize(void);
void SH_ProcessIncomingData(const uint8_t *data, uint8_t size);
void SH_Process(uint8_t count, const uint8_t *serial, uint8_t length, uint32_t now);
uint8_t SH_ApplyFrame(argb_led_t *leds, uint8_t count);

#endif
