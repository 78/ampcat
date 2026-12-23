#ifndef __USBHS_APP_H__
#define __USBHS_APP_H__

#include <stdint.h>

extern volatile uint8_t  g_usb_configured;
extern volatile uint8_t  g_usb_is_hs;
extern volatile uint8_t  g_ep1_rx_ready;
extern volatile uint16_t g_ep1_rx_len;
extern uint8_t           g_ep1_rx_buf[512];

void    usbhs_app_init(uint8_t clock_from_hse);
void    usbhs_app_deinit(void);

/* EP1 Control Response (0x81) & RX re-arm (0x01) */
void    usbhs_app_send_ep1(const uint8_t *data, uint16_t len);
void    usbhs_app_rearm_ep1_rx(void);
uint8_t usbhs_app_ep1_tx_busy(void);

/* EP2 High-Speed Async Stream (0x82) */
uint8_t usbhs_app_ep2_tx_busy(void);
uint8_t usbhs_app_send_ep2(const uint8_t *data, uint16_t len);
uint16_t usbhs_app_max_pkt(void);

#endif
