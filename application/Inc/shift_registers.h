/**
  ******************************************************************************
  * @file           : shift_registers.h
  * @brief          : Header for shift_registers.c file.
  ******************************************************************************
  */

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __SHIFT_REGISTERS_H__
#define __SHIFT_REGISTERS_H__

#include "common_types.h"
#include "periphery.h"

#define HC165_TICK_DELAY			2
#define CD4021_TICK_DELAY			6

void ShiftRegistersInit(dev_config_t * p_dev_config);
uint8_t ShiftRegisterCount(unsigned i);
void ShiftRegistersGet(uint8_t *raw, uint8_t *pos, uint8_t mask);

#endif 	/* __SHIFT_REGISTERS_H__ */

