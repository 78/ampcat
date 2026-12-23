#include "usbhs_bl.h"
#include "ch32v30x.h"
#include "ch32v30x_usb.h"
#include <string.h>

#define USBHS_EP0_SIZE      64u
#define USBHS_EP2_SIZE      64u
#define BL_VENDOR_MSOS20    0x20u

typedef struct __attribute__((packed)) {
    uint8_t  bRequestType;
    uint8_t  bRequest;
    uint16_t wValue;
    uint16_t wIndex;
    uint16_t wLength;
} usb_setup_req_t;

static __attribute__((aligned(4))) uint8_t s_ep0_buf[USBHS_EP0_SIZE];
static __attribute__((aligned(4))) uint8_t s_ep2_rx_dma[USBHS_EP2_SIZE];
static __attribute__((aligned(4))) uint8_t s_ep2_tx_dma[USBHS_EP2_SIZE];

volatile uint8_t  g_usb_configured = 0u;
volatile uint8_t  g_ep2_rx_ready   = 0u;
volatile uint16_t g_ep2_rx_len     = 0u;
uint8_t           g_ep2_rx_buf[64];

static volatile uint8_t  s_ep2_tx_busy   = 0u;
static volatile uint8_t  s_setup_req     = 0xFFu;
static volatile uint16_t s_setup_len     = 0u;
static volatile uint8_t  s_dev_addr      = 0u;
static volatile uint8_t  s_dev_cfg       = 0u;
static const uint8_t    *s_descr_ptr     = NULL;

/* Device Descriptor: VID 0x4348, PID 0x55E0 (USB 2.10 for BOS / MS OS 2.0 WinUSB) */
static const uint8_t k_dev_descr[18] = {
    18,                         /* bLength */
    USB_DESCR_TYP_DEVICE,       /* bDescriptorType */
    0x10, 0x02,                 /* bcdUSB 2.10 (enables BOS) */
    0xFF,                       /* bDeviceClass: Vendor Specific */
    0x00,                       /* bDeviceSubClass */
    0x00,                       /* bDeviceProtocol */
    USBHS_EP0_SIZE,             /* bMaxPacketSize0 */
    0x48, 0x43,                 /* idVendor  = 0x4348 */
    0xE0, 0x55,                 /* idProduct = 0x55E0 */
    0x01, 0x01,                 /* bcdDevice = 1.01 */
    1,                          /* iManufacturer */
    2,                          /* iProduct */
    3,                          /* iSerialNumber */
    1                           /* bNumConfigurations */
};

/* MS OS 2.0 Descriptor Set: auto-bind WINUSB on Windows 8.1+ for zero-driver WebUSB OTA */
static const uint8_t k_msos20_descr[30] = {
    0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x06, 0x1E, 0x00,
    0x14, 0x00, 0x03, 0x00, 'W','I','N','U','S','B',0,0, 0,0,0,0,0,0,0,0
};

/* BOS Descriptor: MS OS 2.0 Platform Capability */
static const uint8_t k_bos_descr[33] = {
    5, USB_DESCR_TYP_BOS, 33, 0, 1,
    28, 0x10, 0x05, 0x00,
    0xDF, 0x60, 0xDD, 0xD8, 0x89, 0x45, 0xC7, 0x4C,
    0x9C, 0xD2, 0x65, 0x9D, 0x9E, 0x64, 0x8A, 0x9F,
    0x00, 0x00, 0x03, 0x06,
    sizeof(k_msos20_descr), 0,
    BL_VENDOR_MSOS20,
    0x00
};

/* Configuration Descriptor: 1 Interface, EP2 IN (0x82) & EP2 OUT (0x02), Bulk 64B */
static const uint8_t k_cfg_descr[32] = {
    /* Configuration Descriptor */
    9, USB_DESCR_TYP_CONFIG, 32, 0, 1, 1, 0, 0x80, 50,
    /* Interface 0 Descriptor */
    9, USB_DESCR_TYP_INTERF, 0, 0, 2, 0xFF, 0xAC, 0x01, 0,
    /* Endpoint 2 IN (0x82), Bulk, 64B */
    7, USB_DESCR_TYP_ENDP, 0x82, 0x02, 64, 0, 0,
    /* Endpoint 2 OUT (0x02), Bulk, 64B */
    7, USB_DESCR_TYP_ENDP, 0x02, 0x02, 64, 0, 0
};

static const uint8_t k_lang_descr[4] = { 4, USB_DESCR_TYP_STRING, 0x09, 0x04 };

static const uint8_t k_manu_descr[] = {
    14, USB_DESCR_TYP_STRING,
    'A',0,'m',0,'p',0,'C',0,'a',0,'t',0
};

static const uint8_t k_prod_descr[] = {
    36, USB_DESCR_TYP_STRING,
    'A',0,'m',0,'p',0,'C',0,'a',0,'t',0,' ',0,
    'B',0,'o',0,'o',0,'t',0,'l',0,'o',0,'a',0,'d',0,'e',0,'r',0
};

/* Built dynamically from CH32V305 96-bit Unique ID */
static uint8_t s_serial_descr[2 + 16 * 2];

static void build_serial_descriptor(void)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t uid0 = *(const volatile uint32_t *)0x1FFFF7E8u;
    uint32_t uid1 = *(const volatile uint32_t *)0x1FFFF7ECu;
    uint32_t uid2 = *(const volatile uint32_t *)0x1FFFF7F0u;
    uint32_t hi = uid0 ^ uid2;
    uint32_t lo = uid1;

    s_serial_descr[0] = sizeof(s_serial_descr);
    s_serial_descr[1] = USB_DESCR_TYP_STRING;
    for (int i = 0; i < 8; i++) {
        uint8_t nib = (uint8_t)((hi >> ((7 - i) * 4)) & 0xFu);
        s_serial_descr[2 + i * 2]     = (uint8_t)hex[nib];
        s_serial_descr[2 + i * 2 + 1] = 0u;
    }
    for (int i = 0; i < 8; i++) {
        uint8_t nib = (uint8_t)((lo >> ((7 - i) * 4)) & 0xFu);
        s_serial_descr[18 + i * 2]     = (uint8_t)hex[nib];
        s_serial_descr[18 + i * 2 + 1] = 0u;
    }
}

static void usbhs_endp_init(void)
{
    USBHSD->ENDP_CONFIG = USBHS_UEP0_T_EN | USBHS_UEP0_R_EN
                        | USBHS_UEP2_T_EN | USBHS_UEP2_R_EN;
    USBHSD->ENDP_TYPE   = 0x00000000u;
    USBHSD->BUF_MODE    = 0x00000000u;

    USBHSD->UEP0_MAX_LEN = USBHS_EP0_SIZE;
    USBHSD->UEP2_MAX_LEN = USBHS_EP2_SIZE;

    USBHSD->UEP0_DMA    = (uint32_t)s_ep0_buf;
    USBHSD->UEP2_RX_DMA = (uint32_t)s_ep2_rx_dma;
    USBHSD->UEP2_TX_DMA = (uint32_t)s_ep2_tx_dma;

    USBHSD->UEP0_TX_LEN  = 0u;
    USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
    USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA0;

    USBHSD->UEP2_TX_LEN  = 0u;
    USBHSD->UEP2_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
    USBHSD->UEP2_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA0;

    s_ep2_tx_busy  = 0u;
    g_ep2_rx_ready = 0u;
    g_ep2_rx_len   = 0u;
}

void usbhs_bl_init(uint8_t clock_from_hse)
{
    build_serial_descriptor();

    /* Configure USBHS PHY PLL: 8 MHz / 2 = 4 MHz reference */
    if (clock_from_hse) {
        RCC_USBHSPLLCLKConfig(RCC_HSBHSPLLCLKSource_HSE);
    } else {
        RCC_USBHSPLLCLKConfig(RCC_HSBHSPLLCLKSource_HSI);
    }
    RCC_USBHSConfig(RCC_USBPLL_Div2);
    RCC_USBHSPLLCKREFCLKConfig(RCC_USBHSPLLCKREFCLK_4M);
    RCC_USBCLK48MConfig(RCC_USBCLK48MCLKSource_USBPHY);
    RCC_USBHSPHYPLLALIVEcmd(ENABLE);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBHS, ENABLE);

    g_usb_configured = 0u;
    s_dev_addr       = 0u;
    s_dev_cfg        = 0u;

    USBHSD->HOST_CTRL = 0x00u;
    USBHSD->HOST_CTRL = USBHS_UH_PHY_SUSPENDM;

    USBHSD->CONTROL = USBHS_UC_CLR_ALL | USBHS_UC_RESET_SIE;
    for (volatile int i = 0; i < 200; i++) {
        __NOP();
    }
    USBHSD->CONTROL = USBHS_UC_DMA_EN | USBHS_UC_INT_BUSY | USBHS_UC_SPEED_FULL;

    USBHSD->INT_EN = USBHS_UIE_SETUP_ACT | USBHS_UIE_TRANSFER
                   | USBHS_UIE_BUS_RST   | USBHS_UIE_SUSPEND;
    USBHSD->DEV_AD = 0u;

    usbhs_endp_init();

    for (volatile int i = 0; i < 1000; i++) {
        __NOP();
    }
    USBHSD->INT_FG = 0xFFu;
    USBHSD->CONTROL |= USBHS_UC_DEV_PU_EN;

    NVIC_EnableIRQ(USBHS_IRQn);
}

void usbhs_bl_deinit(void)
{
    NVIC_DisableIRQ(USBHS_IRQn);
    USBHSD->INT_EN = 0x00u;
    USBHSD->CONTROL &= (uint8_t)~USBHS_UC_DEV_PU_EN;
    USBHSD->CONTROL = USBHS_UC_CLR_ALL | USBHS_UC_RESET_SIE;
    for (volatile int i = 0; i < 1000; i++) {
        __NOP();
    }
    USBHSD->CONTROL   = 0x00u;
    USBHSD->HOST_CTRL = 0x00u;
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBHS, DISABLE);
    RCC_USBHSPHYPLLALIVEcmd(DISABLE);
    g_usb_configured = 0u;
}

void usbhs_bl_send_ep2(const uint8_t *data, uint16_t len)
{
    if (len > USBHS_EP2_SIZE) {
        len = USBHS_EP2_SIZE;
    }
    memcpy(s_ep2_tx_dma, data, len);
    s_ep2_tx_busy = 1u;
    USBHSD->UEP2_TX_LEN = len;
    USBHSD->UEP2_TX_CTRL = (uint8_t)((USBHSD->UEP2_TX_CTRL & ~USBHS_UEP_T_RES_MASK)
                                     | USBHS_UEP_T_RES_ACK);
}

void usbhs_bl_rearm_ep2_rx(void)
{
    g_ep2_rx_ready = 0u;
    USBHSD->UEP2_RX_CTRL = (uint8_t)((USBHSD->UEP2_RX_CTRL & ~USBHS_UEP_R_RES_MASK)
                                     | USBHS_UEP_R_RES_ACK);
}

uint8_t usbhs_bl_ep2_tx_busy(void)
{
    return s_ep2_tx_busy;
}

void USBHS_IRQHandler(void) __attribute__((interrupt("machine")));
void USBHS_IRQHandler(void)
{
    uint8_t intflag = USBHSD->INT_FG;
    uint8_t intst   = USBHSD->INT_ST;

    if (intflag & USBHS_UIF_TRANSFER) {
        uint8_t endp  = intst & USBHS_UIS_ENDP_MASK;
        uint8_t token = intst & USBHS_UIS_TOKEN_MASK;

        if (endp == 0u) {
            if (token == USBHS_UIS_TOKEN_IN) {
                switch (s_setup_req) {
                case USB_GET_DESCRIPTOR: {
                    uint16_t len = (s_setup_len >= USBHS_EP0_SIZE) ? USBHS_EP0_SIZE : s_setup_len;
                    if (len > 0u && s_descr_ptr != NULL) {
                        memcpy(s_ep0_buf, s_descr_ptr, len);
                        s_descr_ptr += len;
                        s_setup_len -= len;
                        USBHSD->UEP0_TX_LEN = len;
                        USBHSD->UEP0_TX_CTRL ^= USBHS_UEP_T_TOG_DATA1;
                    } else {
                        USBHSD->UEP0_TX_LEN  = 0u;
                        USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_NAK;
                        USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA1;
                        s_descr_ptr = NULL;
                    }
                    break;
                }
                case USB_SET_ADDRESS:
                    USBHSD->DEV_AD       = s_dev_addr & 0x7Fu;
                    USBHSD->UEP0_TX_LEN  = 0u;
                    USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_NAK;
                    USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK;
                    break;
                default:
                    USBHSD->UEP0_TX_LEN  = 0u;
                    USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_NAK;
                    USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK;
                    s_descr_ptr = NULL;
                    break;
                }
            } else if (token == USBHS_UIS_TOKEN_OUT) {
                USBHSD->UEP0_TX_LEN  = 0u;
                USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_NAK;
                USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK;
            }
        } else if (endp == 2u) {
            if (token == USBHS_UIS_TOKEN_IN) {
                USBHSD->UEP2_TX_LEN = 0u;
                USBHSD->UEP2_TX_CTRL = (uint8_t)(((USBHSD->UEP2_TX_CTRL ^ USBHS_UEP_T_TOG_DATA1)
                                                  & ~USBHS_UEP_T_RES_MASK)
                                                 | USBHS_UEP_T_RES_NAK);
                s_ep2_tx_busy = 0u;
            } else if (token == USBHS_UIS_TOKEN_OUT) {
                if (intst & USBHS_UIS_TOG_OK) {
                    uint16_t rxlen = USBHSD->RX_LEN;
                    if (rxlen > USBHS_EP2_SIZE) {
                        rxlen = USBHS_EP2_SIZE;
                    }
                    memcpy(g_ep2_rx_buf, s_ep2_rx_dma, rxlen);
                    g_ep2_rx_len = rxlen;
                    /* Toggle expected RX DATA0/1 and NAK until main loop finishes command */
                    USBHSD->UEP2_RX_CTRL = (uint8_t)(((USBHSD->UEP2_RX_CTRL ^ USBHS_UEP_R_TOG_DATA1)
                                                      & ~USBHS_UEP_R_RES_MASK)
                                                     | USBHS_UEP_R_RES_NAK);
                    g_ep2_rx_ready = 1u;
                }
            }
        }
        USBHSD->INT_FG = USBHS_UIF_TRANSFER;
    } else if (intflag & USBHS_UIF_SETUP_ACT) {
        const usb_setup_req_t *req = (const usb_setup_req_t *)s_ep0_buf;
        uint8_t  req_type = req->bRequestType;
        uint8_t  bReq     = req->bRequest;
        uint16_t wValue   = req->wValue;
        uint16_t wIndex   = req->wIndex;
        uint16_t wLength  = req->wLength;

        s_setup_req = bReq;
        s_setup_len = wLength;
        s_descr_ptr = NULL;

        uint16_t len = 0u;
        uint8_t  err = 0u;

        if ((req_type & USB_REQ_TYP_MASK) == USB_REQ_TYP_VENDOR) {
            if (bReq == BL_VENDOR_MSOS20 && wIndex == 0x0007u) {
                s_descr_ptr = k_msos20_descr;
                len = sizeof(k_msos20_descr);
                if (s_setup_len > len) {
                    s_setup_len = len;
                }
                len = (s_setup_len >= USBHS_EP0_SIZE) ? USBHS_EP0_SIZE : s_setup_len;
                memcpy(s_ep0_buf, s_descr_ptr, len);
                s_descr_ptr += len;
                s_setup_len -= len;
            } else {
                err = 1u;
            }
        } else if ((req_type & USB_REQ_TYP_MASK) != USB_REQ_TYP_STANDARD) {
            err = 1u;
        } else {
            switch (bReq) {
            case USB_GET_DESCRIPTOR:
                switch (wValue >> 8) {
                case USB_DESCR_TYP_DEVICE:
                    s_descr_ptr = k_dev_descr;
                    len = sizeof(k_dev_descr);
                    break;
                case USB_DESCR_TYP_CONFIG:
                    s_descr_ptr = k_cfg_descr;
                    len = sizeof(k_cfg_descr);
                    break;
                case USB_DESCR_TYP_BOS:
                    s_descr_ptr = k_bos_descr;
                    len = sizeof(k_bos_descr);
                    break;
                case USB_DESCR_TYP_STRING:
                    switch (wValue & 0xFFu) {
                    case 0:
                        s_descr_ptr = k_lang_descr;
                        len = sizeof(k_lang_descr);
                        break;
                    case 1:
                        s_descr_ptr = k_manu_descr;
                        len = sizeof(k_manu_descr);
                        break;
                    case 2:
                        s_descr_ptr = k_prod_descr;
                        len = sizeof(k_prod_descr);
                        break;
                    case 3:
                        s_descr_ptr = s_serial_descr;
                        len = sizeof(s_serial_descr);
                        break;
                    default:
                        err = 1u;
                        break;
                    }
                    break;
                default:
                    err = 1u;
                    break;
                }
                if (!err) {
                    if (s_setup_len > len) {
                        s_setup_len = len;
                    }
                    len = (s_setup_len >= USBHS_EP0_SIZE) ? USBHS_EP0_SIZE : s_setup_len;
                    memcpy(s_ep0_buf, s_descr_ptr, len);
                    s_descr_ptr += len;
                    s_setup_len -= len;
                }
                break;

            case USB_SET_ADDRESS:
                s_dev_addr = (uint8_t)(wValue & 0x7Fu);
                len = 0u;
                break;

            case USB_GET_CONFIGURATION:
                s_ep0_buf[0] = s_dev_cfg;
                len = (wLength >= 1u) ? 1u : 0u;
                s_setup_len = 0u;
                break;

            case USB_SET_CONFIGURATION:
                s_dev_cfg = (uint8_t)(wValue & 0xFFu);
                g_usb_configured = (s_dev_cfg != 0u) ? 1u : 0u;
                /* Reset EP2 toggles cleanly */
                USBHSD->UEP2_TX_LEN  = 0u;
                USBHSD->UEP2_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
                USBHSD->UEP2_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA0;
                s_ep2_tx_busy  = 0u;
                g_ep2_rx_ready = 0u;
                len = 0u;
                break;

            case USB_CLEAR_FEATURE:
                if ((req_type & USB_REQ_RECIP_MASK) == USB_REQ_RECIP_ENDP && wValue == 0u) {
                    if ((wIndex & 0xFFu) == 0x82u) {
                        USBHSD->UEP2_TX_LEN  = 0u;
                        USBHSD->UEP2_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
                        s_ep2_tx_busy = 0u;
                    } else if ((wIndex & 0xFFu) == 0x02u) {
                        USBHSD->UEP2_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA0;
                        g_ep2_rx_ready = 0u;
                    } else {
                        err = 1u;
                    }
                } else {
                    err = 1u;
                }
                len = 0u;
                break;

            case USB_SET_FEATURE:
                if ((req_type & USB_REQ_RECIP_MASK) == USB_REQ_RECIP_ENDP && wValue == 0u) {
                    if ((wIndex & 0xFFu) == 0x82u) {
                        USBHSD->UEP2_TX_CTRL = (uint8_t)((USBHSD->UEP2_TX_CTRL & ~USBHS_UEP_T_RES_MASK)
                                                         | USBHS_UEP_T_RES_STALL);
                    } else if ((wIndex & 0xFFu) == 0x02u) {
                        USBHSD->UEP2_RX_CTRL = (uint8_t)((USBHSD->UEP2_RX_CTRL & ~USBHS_UEP_R_RES_MASK)
                                                         | USBHS_UEP_R_RES_STALL);
                    } else {
                        err = 1u;
                    }
                } else {
                    err = 1u;
                }
                len = 0u;
                break;

            case USB_GET_INTERFACE:
                s_ep0_buf[0] = 0u;
                len = (wLength >= 1u) ? 1u : 0u;
                s_setup_len = 0u;
                break;

            case USB_SET_INTERFACE:
                len = 0u;
                break;

            case USB_GET_STATUS:
                s_ep0_buf[0] = 0u;
                s_ep0_buf[1] = 0u;
                if ((req_type & USB_REQ_RECIP_MASK) == USB_REQ_RECIP_ENDP) {
                    if ((wIndex & 0xFFu) == 0x82u &&
                        (USBHSD->UEP2_TX_CTRL & USBHS_UEP_T_RES_MASK) == USBHS_UEP_T_RES_STALL) {
                        s_ep0_buf[0] = 1u;
                    } else if ((wIndex & 0xFFu) == 0x02u &&
                               (USBHSD->UEP2_RX_CTRL & USBHS_UEP_R_RES_MASK) == USBHS_UEP_R_RES_STALL) {
                        s_ep0_buf[0] = 1u;
                    }
                }
                len = (wLength >= 2u) ? 2u : wLength;
                s_setup_len = 0u;
                break;

            default:
                err = 1u;
                break;
            }
        }

        if (err) {
            s_setup_req = 0xFFu;
            USBHSD->UEP0_TX_LEN  = 0u;
            USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_STALL;
            USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_STALL;
        } else {
            USBHSD->UEP0_TX_LEN  = (req_type & 0x80u) ? len : 0u;
            USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_ACK | USBHS_UEP_T_TOG_DATA1;
            USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA1;
        }
        USBHSD->INT_FG = USBHS_UIF_SETUP_ACT;
    } else if (intflag & USBHS_UIF_BUS_RST) {
        s_dev_addr       = 0u;
        s_dev_cfg        = 0u;
        g_usb_configured = 0u;
        USBHSD->DEV_AD   = 0u;
        usbhs_endp_init();
        USBHSD->INT_FG = USBHS_UIF_BUS_RST;
    } else if (intflag & USBHS_UIF_SUSPEND) {
        USBHSD->INT_FG = USBHS_UIF_SUSPEND;
    } else {
        USBHSD->INT_FG = intflag;
    }
}
