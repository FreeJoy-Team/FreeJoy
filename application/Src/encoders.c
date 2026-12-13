/**
  ******************************************************************************
  * @file           : encoders.c
  * @brief          : Encoders driver implementation
		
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

#include "encoders.h"
#include <string.h>

encoder_state_t encoders_state[MAX_ENCODERS_NUM];

// A short SPSC queue per encoder. TIM2 owns the producer and the axis count,
// the foreground owns the consumer and all logical button states.
#define QUEUE_SIZE 4U
#define MAX_LAG_MS 250U
enum { IDLE, PRESSED, RELEASED };
typedef struct {
    uint8_t a, b, started, previous, candidate;
    int8_t travel;
    uint8_t blockedA, blockedB;
    volatile uint8_t head, tail;
    volatile uint8_t button[QUEUE_SIZE];
    volatile uint32_t queuedAt[QUEUE_SIZE];
    uint8_t phase, active;
    uint32_t changedAt, report;
} decoder_t;

static decoder_t decoders[MAX_ENCODERS_NUM];
static uint8_t count;

static void EncoderFastInit(dev_config_t *cfg)
{
    TIM_TimeBaseInitTypeDef timer;
    TIM_ICInitTypeDef input;
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_TIM1, ENABLE);
    TIM_TimeBaseStructInit(&timer);
    timer.TIM_Period = 65535;
    TIM_TimeBaseInit(TIM1, &timer);

    // ICxF = 3: reject short spikes on both channels (8 samples at fCK_INT).
    TIM_ICStructInit(&input);
    input.TIM_ICFilter = 3;
    input.TIM_Channel = TIM_Channel_1;
    TIM_ICInit(TIM1, &input);
    input.TIM_Channel = TIM_Channel_2;
    TIM_ICInit(TIM1, &input);
    TIM_EncoderInterfaceConfig(TIM1,
        cfg->encoders[0] == ENCODER_CONF_4x ? TIM_EncoderMode_TI12 : TIM_EncoderMode_TI1,
        TIM_ICPolarity_Falling, TIM_ICPolarity_Falling);
    TIM1->CNT = 0;
    TIM_Cmd(TIM1, ENABLE);
}

static uint8_t layerBit(uint8_t layer)
{
    return layer ? 1U << (layer - 1) : 0;
}

void EncodersInit(dev_config_t *cfg)
{
    memset(encoders_state, 0, sizeof(encoders_state));
    memset(decoders, 0, sizeof(decoders));
    for (unsigned i = 0; i < MAX_ENCODERS_NUM; ++i)
        encoders_state[i].pin_a = encoders_state[i].pin_b = -1;
    if (cfg->pins[8] == FAST_ENCODER && cfg->pins[9] == FAST_ENCODER) {
        encoders_state[0].pin_a = 8;
        encoders_state[0].pin_b = 9;
        EncoderFastInit(cfg);
    }
    // Preserve channel numbers, even when a pair has an unassigned input.
    count = 0;
    int b = 0;
    for (int a = 0; a < MAX_BUTTONS_NUM && count < MAX_ENCODERS_NUM - 1; ++a) {
        if (cfg->buttons[a].type != ENCODER_INPUT_A) continue;
        while (b < MAX_BUTTONS_NUM && cfg->buttons[b].type != ENCODER_INPUT_B) ++b;
        if (b == MAX_BUTTONS_NUM) break;
        decoder_t *d = &decoders[++count];
        d->a = cfg->buttons[a].physical_num;
        d->b = cfg->buttons[b].physical_num;
        if (d->a < ButtonsPhysicalCount() && d->b < ButtonsPhysicalCount() && d->a != d->b) {
            encoders_state[count].pin_a = a;
            encoders_state[count].pin_b = b;
        }
        ++b;
    }
    for (unsigned i = 1; i <= count; ++i) {
        decoder_t *d = &decoders[i];
        for (unsigned k = 1; k <= count; ++k) {
            const encoder_state_t *other = &encoders_state[k];
            if (other->pin_a < 0) continue;
            if (d->a == decoders[k].a)
                d->blockedA |= layerBit(cfg->buttons[other->pin_a].shift_modificator);
            if (d->b == decoders[k].b)
                d->blockedB |= layerBit(cfg->buttons[other->pin_b].shift_modificator);
        }
    }
}

static int decode(decoder_t *d, uint8_t sample, encoder_t mode)
{
    static const int8_t delta[16] = {
         0, 1,-1, 0, -1, 0, 0, 1,
         1, 0, 0,-1,  0,-1, 1, 0
    };
    if (!d->started) {
        d->started = 1;
        d->candidate = d->previous = sample;
        return 0;
    }
    if (mode == ENCODER_CONF_4x) {
        // Delay one scan. A return to the stable state cancels a bounce.
        // Another valid forward edge confirms the pending edge at speed.
        uint8_t pending = d->candidate;
        d->candidate = sample;
        if (sample == d->previous) return 0;
        if ((pending ^ sample) == 3 || (pending ^ d->previous) == 3) {
            d->previous = sample;
            return 0;
        }
        sample = pending;
    }
    if (sample == d->previous) return 0;
    int step = delta[d->previous * 4 + sample];
    d->previous = sample;
    if (!step) {
        d->travel = 0; // both bits changed: direction cannot be inferred
        return 0;
    }
    d->travel += step;
    int threshold = mode == ENCODER_CONF_4x ? 1 : mode == ENCODER_CONF_2x ? 2 : 4;
    if (d->travel > -threshold && d->travel < threshold) return 0;
    d->travel = 0;
    return step;
}

static int enabled(const dev_config_t *cfg, const decoder_t *d, uint8_t button)
{
    const button_t *b = &cfg->buttons[button];
    uint8_t mask = b->type == ENCODER_INPUT_A ? d->blockedA : d->blockedB;
    return b->shift_modificator ? (shifts_state & layerBit(b->shift_modificator)) : !(shifts_state & mask);
}

void EncoderProcess(const dev_config_t *cfg, uint32_t now)
{
    if (encoders_state[0].pin_a >= 0)
        encoders_state[0].cnt = (int16_t)TIM1->CNT;
    for (unsigned i = 1; i <= count; ++i) {
        encoder_state_t *e = &encoders_state[i];
        decoder_t *d = &decoders[i];
        if (e->pin_a < 0) continue;
        uint8_t sample = (raw_buttons_data[d->a] != 0) | ((raw_buttons_data[d->b] != 0) << 1);
        int step = decode(d, sample, cfg->encoders[i]);
        if (!step) continue;
        if ((step > 0 && e->cnt < AXIS_MAX_VALUE) || (step < 0 && e->cnt > AXIS_MIN_VALUE))
            e->cnt += step;
        uint8_t button = step > 0 ? e->pin_a : e->pin_b;
        uint8_t head = d->head;
        if (!enabled(cfg, d, button) || (uint8_t)(head - d->tail) >= QUEUE_SIZE) continue;
        d->button[head % QUEUE_SIZE] = button;
        d->queuedAt[head % QUEUE_SIZE] = now;
        d->head = head + 1;
    }
}

static uint16_t pressTime(const dev_config_t *cfg, uint8_t button)
{
    switch (cfg->buttons[button].press_timer) {
        case BUTTON_TIMER_1: return cfg->button_timer1_ms;
        case BUTTON_TIMER_2: return cfg->button_timer2_ms;
        case BUTTON_TIMER_3: return cfg->button_timer3_ms;
        default: return cfg->encoder_press_time_ms;
    }
}

void EncoderPulses(const dev_config_t *cfg, uint32_t report, uint32_t now)
{
    for (unsigned i = 1; i <= count; ++i) {
        decoder_t *d = &decoders[i];
        uint32_t elapsed = now - d->changedAt;
        // Require an accepted HID report for both edges. A disconnected
        // host must not hold an internal button or LED indefinitely.
        int visible = report != d->report || elapsed >= 2U * cfg->exchange_period_ms + 10U;
        if (d->phase == PRESSED) {
            if (enabled(cfg, d, d->active) &&
                (!visible || elapsed < pressTime(cfg, d->active))) continue;
            logical_buttons_state[d->active].current_state = 0;
            d->phase = RELEASED;
            d->changedAt = now;
            d->report = report;
            continue;
        }
        if (d->phase == RELEASED && !visible) continue;
        d->phase = IDLE;
        uint8_t tail = d->tail;
        if (tail == d->head) continue;
        uint8_t button = d->button[tail % QUEUE_SIZE];
        uint32_t age = now - d->queuedAt[tail % QUEUE_SIZE];
        d->tail = tail + 1;
        if (age > MAX_LAG_MS || !enabled(cfg, d, button)) continue;
        d->active = button;
        d->changedAt = now;
        d->report = report;
        d->phase = PRESSED;
        logical_buttons_state[button].current_state = 1;
    }
}
