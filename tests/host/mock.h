// Host-only substitutes for the STM32 peripherals. Compile with -include.
#ifndef FREEJOY_TEST_HW_H
#define FREEJOY_TEST_HW_H
#include <stdint.h>
#include <string.h>
#include "common_types.h"
#define __PERIPHERY_H__
#define __SPI_H__
typedef struct { uint32_t ODR, IDR; } GPIO_TypeDef;
typedef struct { GPIO_TypeDef *port; uint16_t pin; uint8_t number; } pin_config_t;
extern pin_config_t pin_config[USED_PINS_NUM];
enum { Bit_RESET, Bit_SET, ENABLE, RCC_APB2Periph_TIM1, TIM_Channel_1, TIM_Channel_2,
       TIM_ICPolarity_Falling, TIM_EncoderMode_TI12, TIM_EncoderMode_TI1 };
typedef struct { unsigned TIM_Period; } TIM_TimeBaseInitTypeDef;
typedef struct { unsigned TIM_Channel, TIM_ICFilter; } TIM_ICInitTypeDef;
typedef struct { unsigned CNT; } test_timer_t;
extern test_timer_t timer1;
#define TIM1 (&timer1)
#define TIM_TimeBaseStructInit(t) ((void)(t))
#define TIM_TimeBaseInit(t,s) ((void)(s))
#define TIM_ICStructInit(t) ((void)(t))
#define TIM_ICInit(t,s) ((void)(s))
#define TIM_EncoderInterfaceConfig(t,m,a,b) ((void)(m))
#define TIM_Cmd(t,x) ((void)0)
#define RCC_APB2PeriphClockCmd(x,y) ((void)0)
#define __NOP() ((void)0)
int64_t GetMillis(void);
void GPIO_WriteBit(GPIO_TypeDef *port, uint16_t pin, unsigned value);
uint8_t GPIO_ReadInputDataBit(GPIO_TypeDef *port, uint16_t pin);
#undef CONFIG_ADDR
extern uint8_t testFlash[CONFIG_PAGE_COUNT * FLASH_PAGE_SIZE];
#define CONFIG_ADDR ((uintptr_t)testFlash)
#define FLASH_Unlock() ((void)0)
#define FLASH_Lock() ((void)0)
#define FLASH_ErasePage(addr) memset((void *)(addr), 0xff, FLASH_PAGE_SIZE)
#define FLASH_ProgramWord(addr, word) memcpy((void *)(addr), &(word), sizeof(word))
#endif
