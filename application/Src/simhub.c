/**
  ******************************************************************************
  * @file           : simhub.c
  * @brief          : simhub data processing implementation
		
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
	
#include "simhub.h"
#include "usb_endp.h"
#include <string.h>

// Single producer (EP4 ISR), single consumer (main). Each side owns one
// 8-bit cursor. Reserve one byte so full and empty are always distinct.
// All shared accesses are volatile, including the bytes before publication.
static volatile uint8_t rx[256];
static volatile uint8_t head, tail;

enum { SYNC, COMMAND, COLORS };
static uint8_t state, prefix, lastHead, frameReady;
static uint32_t lastProgress;
static rgb_t pending[NUM_RGB_LEDS];
#define SH_TIMEOUT_MS 400U
#define SH_SCAN_BUDGET 64U

void SH_Init(void)
{
    head = tail = 0;
    state = SYNC;
    prefix = frameReady = lastHead = 0;
    lastProgress = 0;
}

uint8_t SH_BufferFreeSize(void)
{
    return (uint8_t)(tail - head - 1);
}

void SH_ProcessIncomingData(const uint8_t *data, uint8_t size)
{
    uint8_t write = head;
    if (size > SH_BufferFreeSize()) return; // never overwrite unread data
    for (unsigned i = 0; i < size; ++i) rx[write++] = data[i];
    head = write;
}

static uint8_t peek(unsigned offset)
{
    return rx[(uint8_t)(tail + offset)];
}

static void resetParser(void)
{
    state = SYNC;
    prefix = 0;
}

static int reply(const uint8_t *text, uint8_t length)
{
    uint8_t line[26]; // longest reply is the 24-byte serial number
    if (length > sizeof(line) - 2) return 1;
    memcpy(line, text, length);
    line[length++] = '\r';
    line[length++] = '\n';
    return CDC_Send_DATA(line, length) != 0;
}

static int respond(const char *cmd, const uint8_t *serial, uint8_t length, uint8_t count)
{
    if (!memcmp(cmd, "proto", 5)) return reply((const uint8_t *)"SIMHUB_1.1", 10);
    if (!memcmp(cmd, "snumb", 5) || !memcmp(cmd, "rnumb", 5)) return reply(serial, length);
    if (!memcmp(cmd, "unloc", 5)) return reply((const uint8_t *)"Upload unlocked", 15);
    if (memcmp(cmd, "ledsc", 5)) return -1; // unknown command
    uint8_t digits[] = { '0' + count / 10, '0' + count % 10 };
    return count < 10 ? reply(digits + 1, 1) : reply(digits, 2);
}

// Inspect at most one command/frame per pass. Leave partial payloads in the
// ring so a corrupt frame cannot swallow the beginning of the next one.
void SH_Process(uint8_t count, const uint8_t *serial, uint8_t length, uint32_t now)
{
    const uint8_t end = head;
    if (end != lastHead) {
        lastHead = end;
        lastProgress = now;
    }
    if (state == SYNC) {
        for (unsigned i = 0; tail != end && i < SH_SCAN_BUDGET; ++i) {
            if (peek(0) == 0xff) {
                if (prefix < 6) ++prefix;
            } else if (prefix >= 3) { // accept existing 3..6 byte preambles
                state = COMMAND;
                break;
            } else {
                prefix = 0;
            }
            ++tail;
        }
    }
    if (state == COMMAND && (uint8_t)(end - tail) >= 5) {
        char cmd[5];
        for (unsigned i = 0; i < sizeof(cmd); ++i) cmd[i] = peek(i);
        if (!memcmp(cmd, "sleds", 5) && count <= NUM_RGB_LEDS) {
            tail += 5;
            state = COLORS;
        } else {
            int result = respond(cmd, serial, length, count);
            if (result == 0 && now - lastProgress < SH_TIMEOUT_MS) return; // retry busy TX
            if (result >= 0) tail += 5;
            resetParser();
            return;
        }
    }
    const unsigned bytes = 3U * count;
    if (state == COLORS && (uint8_t)(end - tail) >= bytes + 3) {
        if (peek(bytes) == 0xff && peek(bytes + 1) == 0xfe && peek(bytes + 2) == 0xfd) {
            for (unsigned i = 0; i < count; ++i) {
                pending[i].r = peek(i * 3);
                pending[i].g = peek(i * 3 + 1);
                pending[i].b = peek(i * 3 + 2);
            }
            tail += bytes + 3;
            frameReady = 1;
        }
        resetParser();
    } else if (now - lastProgress >= SH_TIMEOUT_MS) {
        resetParser(); // next pass scans any retained bytes for a fresh header
    }
}

// Only the foreground calls this, and only while the LED DMA is idle.
uint8_t SH_ApplyFrame(argb_led_t *leds, uint8_t count)
{
    if (!frameReady || count > NUM_RGB_LEDS) return 0;
    for (unsigned i = 0; i < count; ++i) leds[i].color = pending[i];
    frameReady = 0;
    return 1;
}
