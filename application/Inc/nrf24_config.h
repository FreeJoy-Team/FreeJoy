/**
 ******************************************************************************
 * @file           : nrf24_config.h
 * @brief          : Configuration transfer over nRF24L01 (CONFIG_IN/CONFIG_OUT)
 *
 *     Implements the same config transfer protocol as USB HID
 *     (EP2_OUT_Callback in usb_endp.c) but over nRF24L01 radio.
 *
 *     Transmitter mode: receives config requests via NRF24, responds
 *     Receiver mode:    proxies USB config to transmitter via NRF24
 *
 ******************************************************************************
 */

#ifndef __NRF24_CONFIG_H__
#define __NRF24_CONFIG_H__

#include "stdint.h"

/**
 * @brief  Process nRF24 config transfer state machine.
 *         Call from main loop.
 *         - Transmitter: handles CONFIG_IN/CONFIG_OUT from receiver
 *         - Receiver: proxies USB config to transmitter via NRF24
 */
void NRF24_Config_Process (void);

/**
 * @brief  Check if config transfer is currently in progress.
 *         Used by TIM2 ISR to block joystick data transmission.
 * @retval 1 = config transfer active, 0 = idle
 */
uint8_t NRF24_Config_IsActive (void);

/**
 * @brief  Update transmitter activity timestamp.
 *         Call from TIM2 ISR when a packet is received from transmitter.
 */
void NRF24_UpdateTransmitterActivity (void);

/**
 * @brief  Check if transmitter is connected (received data within 3 seconds).
 * @retval 1 = connected, 0 = disconnected
 */
uint8_t NRF24_IsTransmitterConnected (void);

/**
 * @brief  Buffer a USB config request for proxy forwarding to transmitter.
 *         Called from EP2_OUT_Callback (USB ISR context) when in receiver mode
 *         and transmitter is connected.
 * @param  buf: USB HID buffer (64 bytes)
 * @param  len: buffer length
 */
void NRF24_Config_SetProxyRequest (uint8_t * buf, uint8_t len);

/**
 * @brief  Check if a proxy config request is pending (buffered but not yet started).
 * @retval 1 = pending, 0 = no pending request
 */
uint8_t NRF24_Config_IsPending (void);

#endif /* __NRF24_CONFIG_H__ */
