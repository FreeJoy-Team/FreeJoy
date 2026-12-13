/**
  ******************************************************************************
  * @file           : config.c
  * @brief          : Config management implementation
		
		FreeJoy software for game device controllers
    Copyright (C) 2020  Yury Vostrenkov (yuvostrenkov@gmail.com)

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.
		
  ******************************************************************************
  */

#include "config.h"
#include <string.h>


app_config_t app_config;

uint8_t DevConfigCheck (dev_config_t * p_dev_config)
{
	uint8_t ret = 0;
	
	if (p_dev_config == NULL)	ret = 1;
	
	return ret;
}

void DevConfigSet (dev_config_t * p_dev_config)
{
	uintptr_t prog_addr;
	
	if (DevConfigCheck(p_dev_config) != 0)
		return;

	prog_addr = CONFIG_ADDR;
	
	FLASH_Unlock();
	for (int i=0; i<CONFIG_PAGE_COUNT; i++)
	{
		FLASH_ErasePage(prog_addr + i * FLASH_PAGE_SIZE);
	}
	
    // Pad the partial final flash word without reading beyond the configuration.
    for (unsigned i = 0; i < sizeof(*p_dev_config); i += 4) {
        uint32_t word = UINT32_MAX;
        unsigned remaining = sizeof(*p_dev_config) - i;
        memcpy(&word, (const uint8_t *)p_dev_config + i, remaining < 4 ? remaining : 4);
        FLASH_ProgramWord(prog_addr + i, word);
    }
	FLASH_Lock();
}

void DevConfigGet (dev_config_t * p_dev_config)
{
    if (!p_dev_config) return;
    memcpy(p_dev_config, (const void *)CONFIG_ADDR, sizeof(*p_dev_config));

    // 1.7.3 uses the same binary layout. Upgrade only the in-memory copy
    // so booting new firmware does not erase the user's flash settings.
    if ((p_dev_config->firmware_version & 0xfff0) == 0x1730)
        p_dev_config->firmware_version = FIRMWARE_VERSION;
}

void AppConfigInit (dev_config_t * p_dev_config)
{
	int8_t prev_a = -1;
	int8_t prev_b = -1;
	
	app_config.axis = 0;
	app_config.axis_cnt = 0;
	app_config.buttons_cnt = 0;
	app_config.pov = 0;
	app_config.pov_cnt = 0;
	app_config.rgb_cnt = 0;
	
	for (uint8_t i=0; i<MAX_AXIS_NUM; i++)
	{
		if (p_dev_config->axis_config[i].out_enabled)	
		{
			app_config.axis |= (1<<i);
			app_config.axis_cnt++;
		}
	}

	for (uint8_t i=0; i<MAX_BUTTONS_NUM; i++)
	{
	
		if (p_dev_config->buttons[i].type == POV1_DOWN ||
					p_dev_config->buttons[i].type == POV1_UP ||
					p_dev_config->buttons[i].type == POV1_LEFT ||
					p_dev_config->buttons[i].type == POV1_RIGHT)
		{
			p_dev_config->buttons[i].is_disabled = 1;
			app_config.pov |= 0x01;
		}
		else if (p_dev_config->buttons[i].type == POV2_DOWN ||
					p_dev_config->buttons[i].type == POV2_UP ||
					p_dev_config->buttons[i].type == POV2_LEFT ||
					p_dev_config->buttons[i].type == POV2_RIGHT)
		{
			p_dev_config->buttons[i].is_disabled = 1;
			app_config.pov |= 0x02;
		}
		else if (p_dev_config->buttons[i].type == POV3_DOWN ||
					p_dev_config->buttons[i].type == POV3_UP ||
					p_dev_config->buttons[i].type == POV3_LEFT ||
					p_dev_config->buttons[i].type == POV3_RIGHT)
		{
			p_dev_config->buttons[i].is_disabled = 1;
			app_config.pov |= 0x04;
		}
		else if (p_dev_config->buttons[i].type == POV4_DOWN ||
					p_dev_config->buttons[i].type == POV4_UP ||
					p_dev_config->buttons[i].type == POV4_LEFT ||
					p_dev_config->buttons[i].type == POV4_RIGHT)
		{
			p_dev_config->buttons[i].is_disabled = 1;
			app_config.pov |= 0x08;
		}
		
		app_config.pov_cnt = ((app_config.pov & 0x08)>>3) + ((app_config.pov & 0x04)>>2) + 
												 ((app_config.pov & 0x02)>>1) + (app_config.pov & 0x01);
		
		if (!p_dev_config->buttons[i].is_disabled && p_dev_config->buttons[i].physical_num >=0)
		{
			app_config.buttons_cnt++;
		}
	}
	
	if (p_dev_config->pins[8] == FAST_ENCODER &&
			p_dev_config->pins[9] == FAST_ENCODER)
	{
		app_config.fast_encoder_cnt++;
	}
	
	if (p_dev_config->pins[10] == LED_RGB_PL9823 || p_dev_config->pins[10] == LED_RGB_WS2812B) // 15-PB4 // 10-PA10
	{
		app_config.rgb_cnt++;
	}
	
	if (p_dev_config->pins[9] == UART_TX)
	{
		app_config.uart_tx_used = 1;
	}
	
	for (int i=0; i<MAX_BUTTONS_NUM; i++)
	{
		if ((p_dev_config->buttons[i].type) == ENCODER_INPUT_A &&  i > prev_a)
		{
			for (int j=0; j<MAX_BUTTONS_NUM; j++)
			{
				if ((p_dev_config->buttons[j].type) == ENCODER_INPUT_B && j > prev_b && app_config.slow_encoder_cnt < MAX_ENCODERS_NUM - 1)
				{
					app_config.slow_encoder_cnt++;
					break;
				}
			}
		}	
	}
	
	for (uint8_t i=0; i<USED_PINS_NUM; i++)
	{
		if (p_dev_config->pins[i] == LED_PWM)	app_config.pwm_cnt++;
	}
}

void AppConfigGet (app_config_t * p_app_config)
{
	memcpy(p_app_config, &app_config, sizeof(app_config_t));
}

uint8_t IsAppConfigEmpty (app_config_t * p_app_config)
{
	if (p_app_config->axis_cnt == 0 && p_app_config->buttons_cnt == 0 &&
		  p_app_config->pov_cnt == 0) return 1;
	return 0;
}

