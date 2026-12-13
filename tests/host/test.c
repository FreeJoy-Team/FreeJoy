#include <assert.h>
#include <stdio.h>
#include "buttons.h"
#include "config.h"
#include "encoders.h"
#include "simhub.h"
#include "led_effects.h"
#include "ws2812b.h"
#include "usb_endp.h"

static dev_config_t cfg;
static GPIO_TypeDef ports[USED_PINS_NUM];
pin_config_t pin_config[USED_PINS_NUM];
test_timer_t timer1;
static unsigned now, reads[USED_PINS_NUM], rows[USED_PINS_NUM];
static unsigned ready, frames, busy;
static char response[27];
static argb_led_t display[NUM_RGB_LEDS];
extern physical_buttons_state_t physical_buttons_state[MAX_BUTTONS_NUM];

int64_t GetMillis(void) { return now; }
void GPIO_WriteBit(GPIO_TypeDef *p, uint16_t pin, unsigned value)
{
    if (!value) ++rows[p - ports];
    p->ODR = value ? pin : 0;
}
uint8_t GPIO_ReadInputDataBit(GPIO_TypeDef *p, uint16_t pin)
{
    ++reads[p - ports];
    return !!(p->IDR & pin);
}
void AnalogGet(analog_data_t *a, analog_data_t *scaled, analog_data_t *raw)
{
    (void)a; (void)raw;
    memset(scaled, 0, MAX_AXIS_NUM * sizeof(*scaled));
}
int8_t CDC_Send_DATA(uint8_t *data, uint8_t len)
{
    if (busy) return 0;
    assert(len < sizeof response);
    memcpy(response, data, len);
    response[len] = 0;
    return -1;
}
void SH_ProcessEndpData(void) {}
int ws2812b_IsReady(void) { return ready; }
void ws2812b_SendRGB(argb_led_t *rgb, unsigned count)
{
    assert(ready && count <= NUM_RGB_LEDS);
    memcpy(display, rgb, count * sizeof(*rgb));
    ++frames;
}

static void reset(void)
{
    memset(&cfg, 0, sizeof cfg);
    memset(logical_buttons_state, 0, sizeof logical_buttons_state);
    memset(raw_buttons_data, 0, sizeof raw_buttons_data);
    memset(physical_buttons_state, 0, sizeof physical_buttons_state);
    memset(cfg.shift_config, -1, sizeof cfg.shift_config);
    for (unsigned i = 0; i < MAX_BUTTONS_NUM; ++i) cfg.buttons[i].physical_num = -1;
    for (unsigned i = 0; i < NUM_RGB_LEDS; ++i) cfg.rgb_leds[i].input_num = -1;
    for (unsigned i = 0; i < USED_PINS_NUM; ++i) {
        pin_config[i].port = &ports[i];
        pin_config[i].pin = 1;
    }
    shifts_state = 0;
    cfg.exchange_period_ms = 5;
    cfg.encoder_press_time_ms = 35;
}
static void init(void)
{
    ShiftRegistersInit(&cfg);
    ButtonsInit(&cfg);
    EncodersInit(&cfg);
}
static void pair(unsigned first, int a, int b, unsigned shift)
{
    cfg.buttons[first].type = ENCODER_INPUT_A;
    cfg.buttons[first + 1].type = ENCODER_INPUT_B;
    cfg.buttons[first].physical_num = a;
    cfg.buttons[first + 1].physical_num = b;
    cfg.buttons[first].shift_modificator = cfg.buttons[first + 1].shift_modificator = shift;
}
static void sample(unsigned s)
{
    raw_buttons_data[0] = s & 1;
    raw_buttons_data[1] = (s >> 1) & 1;
    EncoderProcess(&cfg, now);
}
static void turn(const char *seq)
{
    while (*seq) sample(*seq++ - '0');
}
static void setup(unsigned mode)
{
    reset();
    cfg.pins[0] = cfg.pins[1] = BUTTON_VCC;
    pair(0, 0, 1, 0);
    cfg.encoders[1] = mode;
    init();
    sample(0);
}
static void testDecode(void)
{
    for (unsigned mode = 0; mode < 3; ++mode) {
        const int steps = 1 << mode;
        setup(mode);
        turn("0100200");
        assert(encoders_state[1].cnt == 0);
        turn("1013200");
        assert(encoders_state[1].cnt == steps);
        turn("23100");
        assert(encoders_state[1].cnt == 0);
        turn("3300");
        assert(encoders_state[1].cnt == 0);
        for (int i = 0; i < 5000; ++i) {
            turn("11332200");
            assert(encoders_state[1].cnt == steps);
            turn("22331100");
            assert(encoders_state[1].cnt == 0);
        }
        encoders_state[1].cnt = AXIS_MAX_VALUE;
        turn("13200");
        assert(encoders_state[1].cnt == AXIS_MAX_VALUE);
        encoders_state[1].cnt = AXIS_MIN_VALUE;
        turn("23100");
        assert(encoders_state[1].cnt == AXIS_MIN_VALUE);
    }
    setup(0);
    pair(0, -1, 1, 0);
    pair(2, 0, 1, 0);
    pair(4, 127, 0, 0);
    cfg.pins[8] = cfg.pins[9] = FAST_ENCODER;
    init();
    timer1.CNT = 65534;
    turn("01320");
    assert(encoders_state[0].cnt == -2 && encoders_state[1].cnt == 0);
    assert(encoders_state[2].cnt == 1 && encoders_state[3].cnt == 0);
}
static void testPulses(void)
{
    now = 0;
    setup(0);
    turn("13201320231013201320");
    assert(encoders_state[1].cnt == 3); // queue bounded, axis independent
    for (int i = 0; i < 4; ++i) {
        int b = i == 2;
        ButtonsReadLogical(&cfg);
        uint8_t out[MAX_BUTTONS_NUM / 8];
        ButtonsGet(out, NULL, NULL, NULL);
        assert(out[0] == (1 << b));
        ButtonsReportSent();
        now += 34;
        ButtonsReadLogical(&cfg);
        assert(logical_buttons_state[b].current_state);
        ++now;
        ButtonsReadLogical(&cfg);
        ButtonsReadLogical(&cfg);
        assert(!logical_buttons_state[0].current_state && !logical_buttons_state[1].current_state);
        ButtonsReportSent();
        now += 5;
    }
    ButtonsReadLogical(&cfg);
    assert(!logical_buttons_state[0].current_state);
    setup(0);
    cfg.buttons[0].press_timer = BUTTON_TIMER_1;
    cfg.button_timer1_ms = 1;
    turn("13201320");
    ButtonsReadLogical(&cfg);
    now += 2;
    ButtonsReadLogical(&cfg);
    assert(logical_buttons_state[0].current_state); // no successful report yet
    ButtonsReportSent();
    ButtonsReadLogical(&cfg);
    assert(!logical_buttons_state[0].current_state);
    now += 300;
    ButtonsReadLogical(&cfg);
    assert(!logical_buttons_state[0].current_state); // stale queue
    setup(0);
    pair(2, 0, 1, 1);
    init();
    shifts_state = 1;
    turn("01320");
    EncoderPulses(&cfg, 0, now);
    assert(!logical_buttons_state[0].current_state && logical_buttons_state[2].current_state);
    shifts_state = 0;
    EncoderPulses(&cfg, 1, now);
    assert(!logical_buttons_state[2].current_state);
}

static void testScan(void)
{
    reset();
    cfg.pins[0] = cfg.pins[1] = BUTTON_ROW;
    cfg.pins[2] = cfg.pins[3] = BUTTON_COLUMN;
    cfg.pins[4] = SHIFT_REG_CLK;
    cfg.pins[5] = SHIFT_REG_LATCH;
    cfg.pins[6] = cfg.pins[7] = SHIFT_REG_DATA;
    cfg.shift_registers[0].button_cnt = 8;
    cfg.shift_registers[1].button_cnt = 8;
    cfg.axes_to_buttons[0].buttons_cnt = 2;
    cfg.pins[8] = cfg.pins[9] = BUTTON_VCC;
    pair(0, 2, 12, 0);
    pair(2, 13, 23, 0);
    init();
    assert(ButtonsPhysicalCount() == 24);
    ports[6].IDR = ports[7].IDR = ports[8].IDR = ports[9].IDR = 1;
    ButtonsReadPhysical(&cfg, 1);
    assert(!rows[0] && rows[1] && !reads[8] && reads[9]);
    assert(!raw_buttons_data[4] && raw_buttons_data[12] && raw_buttons_data[23]);
    ButtonsReadPhysical(&cfg, 0);
    assert(rows[0] && reads[8] && raw_buttons_data[4] && raw_buttons_data[22]);
    reset();
    cfg.pins[0] = BUTTON_GND;
    cfg.buttons[0].physical_num = cfg.buttons[127].physical_num = 0;
    cfg.buttons[0].type = cfg.buttons[127].type = BUTTON_NORMAL;
    init();
    physical_buttons_state[0].current_state = 1;
    for (int i = 0; i < 4; ++i) { now += 10; ButtonsReadLogical(&cfg); }
    assert(logical_buttons_state[0].current_state && logical_buttons_state[127].current_state);
    cfg.buttons[127].shift_modificator = 1;
    cfg.shift_config[0].button = 4;
    logical_buttons_state[4].current_state = 1;
    init();
    for (int i = 0; i < 4; ++i) { now += 10; ButtonsReadLogical(&cfg); }
    assert(!logical_buttons_state[0].current_state && logical_buttons_state[127].current_state);
    reset();
    cfg.pins[0] = SHIFT_REG_CLK;
    cfg.pins[1] = SHIFT_REG_LATCH;
    cfg.pins[2] = SHIFT_REG_DATA;
    cfg.shift_registers[0].button_cnt = 127;
    cfg.axes_to_buttons[0].buttons_cnt = 2;
    cfg.axes_to_buttons[0].points[1] = 255;
    init();
    ButtonsReadPhysical(&cfg, 0);
    assert(ButtonsPhysicalCount() == 128 && raw_buttons_data[127]);
}

static uint8_t serial[] = "123456789012345678901234";
static void poll(void) { SH_Process(50, serial, 24, now); }
static void feed(const uint8_t *data, unsigned size, unsigned chunk)
{
    while (size) {
        unsigned n = size > chunk ? chunk : size;
        assert(SH_BufferFreeSize() >= n);
        SH_ProcessIncomingData(data, n);
        data += n;
        size -= n;
        poll();
    }
}
static void testFrames(void)
{
    uint8_t packet[164];
    memset(packet, 255, 6);
    memcpy(packet + 6, "sleds", 5);
    for (int i = 0; i < 150; ++i) packet[11+i] = i;
    memset(packet + 33, 255, 12); // preamble is legal RGB data
    memcpy(packet + 161, "\xff\xfe\xfd", 3);
    SH_Init();
    for (unsigned chunk = 1; chunk <= 64; ++chunk) {
        feed(packet, sizeof packet, chunk);
        assert(SH_ApplyFrame(display, 50));
        assert(display[49].color.b == 149 && display[0].color.g == 1);
        assert(!SH_ApplyFrame(display, 50));
    }
    for (unsigned cut = 0; cut < sizeof packet; ++cut) {
        SH_Init();
        feed(packet, cut, 64);
        assert(!SH_ApplyFrame(display, 50));
        now += 401;
        for (int i = 0; i < 6; ++i) poll();
        feed(packet, sizeof packet, 64);
        for (int i = 0; i < 6; ++i) poll();
        assert(SH_ApplyFrame(display, 50));
    }
    packet[163] = 0;
    feed(packet, sizeof packet, 64);
    assert(!SH_ApplyFrame(display, 50));
    packet[163] = 253;
    feed(packet, sizeof packet, 64);
    for (int i = 0; i < 5; ++i) poll();
    assert(SH_ApplyFrame(display, 50));
    SH_Init();
    for (int i = 0; i < 3; ++i) SH_ProcessIncomingData(packet + 64*(i%2), 64);
    assert(SH_BufferFreeSize() == 63);
    SH_ProcessIncomingData(packet, 64);
    assert(SH_BufferFreeSize() == 63);
    SH_Init();
    const char *commands[] = {"proto", "snumb", "rnumb", "ledsc", "unloc"};
    const char *answers[] = {"SIMHUB_1.1\r\n","123456789012345678901234\r\n",
                             "123456789012345678901234\r\n","50\r\n","Upload unlocked\r\n"};
    for (unsigned i = 0; i < 5; ++i) {
        memcpy(packet + 6, commands[i], 5);
        busy = 1;
        response[0] = 0;
        feed(packet, 11, 1);
        assert(!response[0]);
        busy = 0;
        poll();
        assert(!strcmp(response, answers[i]));
    }
    memcpy(packet + 6, "sleds", 5);
    reset();
    cfg.rgb_count = 50;
    cfg.rgb_effect = WS2812B_SIMHUB;
    ready = 1;
    ArgbLed_Process(&cfg, serial, 24, now);
    ready = 0;
    for (int i = 0; i < 1000; ++i) {
        packet[11] = i;
        for (unsigned j = 0; j < 164; j += 64) {
            SH_ProcessIncomingData(packet+j, j == 128 ? 36 : 64);
            ArgbLed_Process(&cfg, serial, 24, ++now);
            assert(!cfg.rgb_leds[0].color.r);
        }
    }
    assert(frames == 1);
    ready = 1;
    ArgbLed_Process(&cfg, serial, 24, now);
    assert(frames == 2 && display[0].color.r == (uint8_t)999);
}
uint8_t testFlash[CONFIG_PAGE_COUNT * FLASH_PAGE_SIZE];
static void testConfig(void)
{
    assert(sizeof(dev_config_t) == 1170 && FIRMWARE_VERSION == 0x1800);
    reset();
    cfg.firmware_version = 0x1730;
    cfg.rgb_leds[49].color.b = 201;
    cfg.buttons[127].physical_num = 127;
    DevConfigSet(&cfg);
    dev_config_t copy;
    DevConfigGet(&copy);
    assert(!memcmp(&cfg, testFlash, sizeof cfg)); // no rewrite during migration
    cfg.firmware_version = FIRMWARE_VERSION;
    assert(!memcmp(&cfg, &copy, sizeof cfg));
    DevConfigSet(&cfg);
    DevConfigGet(&copy);
    assert(!memcmp(&cfg, &copy, sizeof cfg));
    assert(testFlash[sizeof cfg] == 0xff);
}
int main(void)
{
    testConfig();
    testDecode();
    testPulses();
    testScan();
    testFrames();
    printf("PASS: encoders, pulse queue, Shift, scan routing, CDC and DMA. Config %zu bytes\n", sizeof cfg);
}
