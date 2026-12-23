#ifndef __USBHS_BL_H__
#define __USBHS_BL_H__

#include <stdint.h>

extern volatile uint8_t g_usb_configured;
extern volatile uint8_t g_ep2_rx_ready;
extern volatile uint16_t g_ep2_rx_len;
extern uint8_t g_ep2_rx_buf[64];

void usbhs_bl_init(uint8_t clock_from_hse);
void usbhs_bl_deinit(void);
void usbhs_bl_send_ep2(const uint8_t *data, uint16_t len);
void usbhs_bl_rearm_ep2_rx(void);
uint8_t usbhs_bl_ep2_tx_busy(void);

#endif
