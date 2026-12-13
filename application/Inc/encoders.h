/**
  ******************************************************************************
  * @file           : encoders.h
  * @brief          : Header for encoders.c file.
  ******************************************************************************
  */

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __ENCODERS_H__
#define __ENCODERS_H__

#include "common_types.h"
#include "periphery.h"
#include "buttons.h"

extern encoder_state_t encoders_state[MAX_ENCODERS_NUM];

void EncoderProcess(const dev_config_t *cfg, uint32_t now);
void EncoderPulses(const dev_config_t *cfg, uint32_t report, uint32_t now);
void EncodersInit (dev_config_t * p_dev_config);

#endif 	/* __BUTTONS_H__ */

