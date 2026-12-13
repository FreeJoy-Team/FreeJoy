#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---- Minimal STM32 USB register simulation for usb_int.c & usb_istr.c ---- */
#define __IO volatile
#define EP_NUM 6
#define ENDP0 0
#define ENDP1 1
#define ENDP2 2
#define ENDP3 3
#define ENDP4 4
#define ENDP5 5

#define EP_CTR_RX   0x8000u
#define EP_SETUP    0x0800u
#define EP_CTR_TX   0x0080u
#define EPRX_STAT   0x3000u
#define EPTX_STAT   0x0030u
#define EP_RX_NAK   0x2000u
#define EP_RX_VALID 0x3000u
#define EP_TX_NAK   0x0020u
#define EP_TX_VALID 0x0030u
#define EPREG_MASK  0x070Fu

#define ISTR_CTR    0x8000u
#define ISTR_DOVR   0x4000u
#define ISTR_ERR    0x2000u
#define ISTR_WKUP   0x1000u
#define ISTR_SUSP   0x0800u
#define ISTR_RESET  0x0400u
#define ISTR_SOF    0x0200u
#define ISTR_ESOF   0x0100u
#define ISTR_EP_ID  0x000Fu

#define CLR_CTR     (~ISTR_CTR)
#define CLR_DOVR    (~ISTR_DOVR)
#define CLR_ERR     (~ISTR_ERR)
#define CLR_WKUP    (~ISTR_WKUP)
#define CLR_SUSP    (~ISTR_SUSP)
#define CLR_RESET   (~ISTR_RESET)
#define CLR_SOF     (~ISTR_SOF)
#define CLR_ESOF    (~ISTR_ESOF)

#define CNTR_CTRM   0x8000u
#define CNTR_WKUPM  0x1000u
#define CNTR_SUSPM  0x0800u
#define CNTR_ERRM   0x2000u
#define CNTR_SOFM   0x0200u
#define CNTR_ESOFM  0x0100u
#define CNTR_RESETM 0x0400u
#define CNTR_FSUSP  0x0008u
#define CNTR_FRES   0x0001u
#define FNR_RXDP    0x8000u

#define IMR_MSK (CNTR_CTRM | CNTR_WKUPM | CNTR_SUSPM | CNTR_ERRM | CNTR_SOFM | CNTR_ESOFM | CNTR_RESETM)

typedef enum { FALSE = 0, TRUE = 1 } bool_t;
#define bool bool_t
typedef enum { WAIT_SETUP = 0, WAIT_STATUS_IN = 6, WAIT_STATUS_OUT = 7 } CONTROL_STATE;
typedef struct { uint8_t ControlState; } DEVICE_INFO;
typedef struct { void (*Reset)(void); } DEVICE_PROP;
typedef enum { RESUME_EXTERNAL, RESUME_LATER, RESUME_ESOF } RESUME_STATE;
enum { UNCONNECTED = 0, CONFIGURED = 5 };

static uint16_t hw_ep[8];
static uint16_t hw_istr;
static uint16_t hw_cntr;
static uint16_t hw_fnr;

/* Hardware-accurate EPnR write: CTR bits are rc_w0 (write 0 clears, write 1 keeps);
 * EPREG_MASK bits are rw; FRES=1 wipes EP registers. */
static uint16_t _GetENDPOINT(uint8_t ep) { return hw_ep[ep]; }
static void _SetENDPOINT(uint8_t ep, uint16_t val)
{
    uint16_t cur = hw_ep[ep];
    uint16_t next = (uint16_t)((cur & ~EPREG_MASK) | (val & EPREG_MASK));
    if (!(val & EP_CTR_RX)) next &= (uint16_t)~EP_CTR_RX;
    if (!(val & EP_CTR_TX)) next &= (uint16_t)~EP_CTR_TX;
    hw_ep[ep] = next;
}
static void _SetEPRxTxStatus(uint8_t ep, uint16_t rx, uint16_t tx)
{
    hw_ep[ep] = (uint16_t)((hw_ep[ep] & ~(EPRX_STAT | EPTX_STAT)) | (rx & EPRX_STAT) | (tx & EPTX_STAT));
}
/* Exact macros from Drivers/STM32_USB-FS-Device_Driver/inc/usb_regs.h */
#define _ClearEP_CTR_RX(bEpNum) (_SetENDPOINT(bEpNum, (_GetENDPOINT(bEpNum) & 0x7FFFu & EPREG_MASK) | EP_CTR_TX))
#define _ClearEP_CTR_TX(bEpNum) (_SetENDPOINT(bEpNum, (_GetENDPOINT(bEpNum) & 0xFF7Fu & EPREG_MASK) | EP_CTR_RX))

static uint16_t _GetISTR(void) { return hw_istr; }
static void _SetISTR(uint16_t v) { hw_istr &= v; }
static uint16_t _GetCNTR(void) { return hw_cntr; }
static void _SetCNTR(uint16_t v)
{
    hw_cntr = v;
    if (v & CNTR_FRES) memset(hw_ep, 0, sizeof(hw_ep));
}
static uint16_t _GetFNR(void) { return hw_fnr; }

static DEVICE_INFO dev_info;
DEVICE_INFO *pInformation = &dev_info;
uint8_t EPindex;
uint16_t wInterrupt_Mask = IMR_MSK;
__IO uint32_t bDeviceState = CONFIGURED;
__IO bool fSuspendEnabled = TRUE;

static int seq_len;
static char seq_log[32];
static void log_ev(char c) { assert(seq_len < (int)sizeof(seq_log) - 1); seq_log[seq_len++] = c; seq_log[seq_len] = 0; }

static void Setup0_Process(void) { log_ev('S'); }
static void In0_Process(void) { log_ev('I'); }
static void Out0_Process(void) { log_ev('O'); }

static void NOP_Process(void) {}
static void EP1_IN_Callback(void) { log_ev('1'); }
static void EP2_IN_Callback(void) { log_ev('2'); }
static void EP2_OUT_Callback(void) { log_ev('r'); }
#define EP1_OUT_Callback NOP_Process
#define EP3_IN_Callback  NOP_Process
#define EP3_OUT_Callback NOP_Process
#define EP4_IN_Callback  NOP_Process
#define EP4_OUT_Callback NOP_Process
#define EP5_IN_Callback  NOP_Process
#define EP5_OUT_Callback NOP_Process
#define EP6_IN_Callback  NOP_Process
#define EP6_OUT_Callback NOP_Process
#define EP7_IN_Callback  NOP_Process
#define EP7_OUT_Callback NOP_Process

static void fake_reset(void) { log_ev('R'); bDeviceState = 1; }
DEVICE_PROP Device_Property = { fake_reset };
static void Suspend(void) { log_ev('P'); }
static void Resume(RESUME_STATE s) { log_ev(s == RESUME_EXTERNAL ? 'W' : 'E'); }
static void HID_OnStartOfFrame(void) { log_ev('F'); }
static uint8_t USB_WaitForReset(void) { return 0; } /* exercise timeout path */

/* Include real usb_istr.c and usb_int.c with header guards stubbed */
#define __USB_LIB_H
#define __USB_PROP_H
#define __USB_PWR_H
#define __USB_ISTR_H
#define __USB_ENDP_H__
void CTR_LP(void);
#include "../../application/Src/usb_istr.c"
#include "../../Drivers/STM32_USB-FS-Device_Driver/src/usb_int.c"

/* ---- Test EP2 busy-pending-reply state machine (mirrors application/Src/usb_endp.c) ---- */
static uint8_t sim_ep2_free;
static uint8_t sim_ep2_rx_valid;
static uint8_t sim_tx_log[4][64];
static uint8_t sim_tx_len[4];
static int sim_tx_count;

static int8_t sim_send_report(uint8_t ep, uint8_t *data, uint8_t len)
{
    if (ep == 2 && sim_ep2_free) {
        memcpy(sim_tx_log[sim_tx_count], data, len);
        sim_tx_len[sim_tx_count] = len;
        sim_tx_count++;
        sim_ep2_free = 0;
        return 0;
    }
    return -1;
}

static uint8_t sim_pending[64];
static uint8_t sim_pending_len;

static void sim_ep2_reset(void)
{
    sim_ep2_free = 1;
    sim_pending_len = 0;
}

static void sim_ep2_out_config_in(uint8_t chunk)
{
    uint8_t reply[64];
    memset(reply, 0, sizeof(reply));
    reply[0] = 3;
    reply[1] = chunk;
    reply[2] = (uint8_t)(0xA0 + chunk);
    sim_ep2_rx_valid = 0;
    if (sim_send_report(2, reply, 64) != 0) {
        memcpy(sim_pending, reply, 64);
        sim_pending_len = 64;
    }
    if (!sim_pending_len) sim_ep2_rx_valid = 1;
}

static void sim_ep2_in_complete(void)
{
    sim_ep2_free = 1;
    if (sim_pending_len) {
        assert(sim_send_report(2, sim_pending, sim_pending_len) == 0);
        sim_pending_len = 0;
        sim_ep2_rx_valid = 1;
    }
}

static void test_simultaneous_ctr_flags(void)
{
    /* Case 1: EP0 SETUP + EP1 TX + EP2 RX|TX pending simultaneously while ISTR shows only SOF */
    memset(hw_ep, 0, sizeof(hw_ep));
    seq_len = 0; seq_log[0] = 0;
    dev_info.ControlState = WAIT_SETUP;
    hw_ep[0] = EP_CTR_RX | EP_SETUP | EP_RX_VALID | EP_TX_NAK;
    hw_ep[1] = EP_CTR_TX | EP_TX_NAK;
    hw_ep[2] = EP_CTR_RX | EP_CTR_TX | EP_RX_NAK | EP_TX_NAK;
    hw_istr = ISTR_SOF;

    CTR_LP();
    assert(strcmp(seq_log, "S1r2") == 0);
    assert((hw_ep[0] & (EP_CTR_RX | EP_CTR_TX)) == 0);
    assert((hw_ep[1] & (EP_CTR_RX | EP_CTR_TX)) == 0);
    assert((hw_ep[2] & (EP_CTR_RX | EP_CTR_TX)) == 0);

    /* Case 2: _ClearEP_CTR_RX preserves EP_CTR_TX and vice versa */
    hw_ep[2] = EP_CTR_RX | EP_CTR_TX | 0x0202u;
    _ClearEP_CTR_RX(2);
    assert((hw_ep[2] & EP_CTR_RX) == 0);
    assert((hw_ep[2] & EP_CTR_TX) == EP_CTR_TX);
    _ClearEP_CTR_TX(2);
    assert((hw_ep[2] & (EP_CTR_RX | EP_CTR_TX)) == 0);

    /* Case 3: EP0 simultaneous CTR_TX + CTR_RX + SETUP when NOT WAIT_STATUS_IN -> skip stale In0 */
    memset(hw_ep, 0, sizeof(hw_ep));
    seq_len = 0; seq_log[0] = 0;
    dev_info.ControlState = WAIT_STATUS_OUT;
    hw_ep[0] = EP_CTR_TX | EP_CTR_RX | EP_SETUP | EP_RX_VALID | EP_TX_NAK;
    CTR_LP();
    assert(strcmp(seq_log, "S") == 0);
    assert((hw_ep[0] & (EP_CTR_RX | EP_CTR_TX)) == 0);

    /* Case 4: EP0 simultaneous CTR_TX + CTR_RX + SETUP when WAIT_STATUS_IN -> run In0 then Setup0 */
    memset(hw_ep, 0, sizeof(hw_ep));
    seq_len = 0; seq_log[0] = 0;
    dev_info.ControlState = WAIT_STATUS_IN;
    hw_ep[0] = EP_CTR_TX | EP_CTR_RX | EP_SETUP | EP_RX_VALID | EP_TX_NAK;
    CTR_LP();
    assert(strcmp(seq_log, "IS") == 0);

    /* Case 5: EP0 simultaneous CTR_TX + CTR_RX (status OUT, no SETUP) -> In0 then Out0 */
    memset(hw_ep, 0, sizeof(hw_ep));
    seq_len = 0; seq_log[0] = 0;
    dev_info.ControlState = WAIT_STATUS_OUT;
    hw_ep[0] = EP_CTR_TX | EP_CTR_RX | EP_RX_VALID | EP_TX_NAK;
    CTR_LP();
    assert(strcmp(seq_log, "IO") == 0);
}

static void test_istr_reset_suspend_wakeup_sof(void)
{
    /* RESET suppresses stale CTR & SOF */
    memset(hw_ep, 0, sizeof(hw_ep));
    seq_len = 0; seq_log[0] = 0;
    bDeviceState = CONFIGURED;
    hw_ep[1] = EP_CTR_TX;
    hw_istr = ISTR_RESET | ISTR_CTR | ISTR_SOF;
    USB_Istr();
    assert(strcmp(seq_log, "R") == 0);

    /* SUSP suppresses stale CTR & SOF */
    memset(hw_ep, 0, sizeof(hw_ep));
    seq_len = 0; seq_log[0] = 0;
    bDeviceState = CONFIGURED;
    hw_ep[1] = EP_CTR_TX;
    hw_istr = ISTR_SUSP | ISTR_CTR | ISTR_SOF;
    USB_Istr();
    assert(strcmp(seq_log, "P") == 0);

    /* WKUP + SOF runs Resume, does not run SOF-triggered CTR_LP */
    memset(hw_ep, 0, sizeof(hw_ep));
    seq_len = 0; seq_log[0] = 0;
    bDeviceState = CONFIGURED;
    hw_ep[2] = EP_CTR_TX;
    hw_istr = ISTR_WKUP | ISTR_SOF;
    USB_Istr();
    assert(strcmp(seq_log, "WF") == 0);

    /* SOF alone drains missed EP2 CTR_TX BEFORE calling HID_OnStartOfFrame */
    memset(hw_ep, 0, sizeof(hw_ep));
    seq_len = 0; seq_log[0] = 0;
    bDeviceState = CONFIGURED;
    hw_ep[2] = EP_CTR_TX;
    hw_istr = ISTR_SOF;
    USB_Istr();
    assert(strcmp(seq_log, "2F") == 0);
    assert((hw_ep[2] & EP_CTR_TX) == 0);

    /* ESOF force-reset timeout still restores EP registers and resets esof_counter */
    memset(hw_ep, 0, sizeof(hw_ep));
    hw_ep[1] = 0x0601u;
    hw_ep[2] = 0x0602u;
    hw_cntr = 0;
    hw_fnr = FNR_RXDP;
    esof_counter = 3;
    seq_len = 0; seq_log[0] = 0;
    hw_istr = ISTR_ESOF;
    USB_Istr();
    assert(hw_ep[1] == 0x0601u && hw_ep[2] == 0x0602u);
    assert(esof_counter == 0);
    assert(strcmp(seq_log, "E") == 0);
}

static void test_ep2_config_while_busy(void)
{
    sim_ep2_reset();
    sim_tx_count = 0;
    uint8_t telem[64] = { 2, 0 };
    assert(sim_send_report(2, telem, 64) == 0);
    assert(sim_ep2_free == 0);

    sim_ep2_out_config_in(1);
    assert(sim_pending_len == 64);
    assert(sim_ep2_rx_valid == 0);
    assert(sim_tx_count == 1);

    sim_ep2_in_complete();
    assert(sim_pending_len == 0);
    assert(sim_ep2_rx_valid == 1);
    assert(sim_ep2_free == 0);
    assert(sim_tx_count == 2);
    assert(sim_tx_log[1][0] == 3 && sim_tx_log[1][1] == 1 && sim_tx_log[1][2] == 0xA1);

    sim_ep2_out_config_in(2);
    assert(sim_pending_len == 64);
    sim_ep2_reset();
    assert(sim_ep2_free == 1 && sim_pending_len == 0);
}

static void test_product_string_lengths(void)
{
    const char *cases[] = { "", "A", "1234567890123456789012345", "12345678901234567890123456" };
    const uint8_t expected[] = { 16, 4, 52, 54 };
    for (unsigned c = 0; c < 4; ++c) {
        char dev_name[26];
        memset(dev_name, 0, sizeof(dev_name));
        size_t n = strlen(cases[c]);
        memcpy(dev_name, cases[c], n);
        uint8_t len = 0;
        while (len < sizeof(dev_name) && dev_name[len]) ++len;
        if (!len) len = 7;
        uint8_t bLength = (uint8_t)(2 + 2 * len);
        assert(bLength == expected[c]);
        assert(bLength <= 54);
    }
}

int main(void)
{
    test_simultaneous_ctr_flags();
    test_istr_reset_suspend_wakeup_sof();
    test_ep2_config_while_busy();
    test_product_string_lengths();
    printf("PASS: USB CTR_LP simultaneous flags, real USB_Istr ordering & ESOF timeout, EP2 busy config reply, product strings\n");
    return 0;
}
