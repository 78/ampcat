#include "usbhs_app.h"
#include "ch32v30x.h"
#include "ch32v30x_usb.h"
#include <string.h>

#define USBHS_EP0_SIZE      64u
#define USBHS_HS_PKT_SIZE   512u
#define USBHS_FS_PKT_SIZE   64u

#define VENDOR_CODE_WEBUSB  0x01u
#define VENDOR_CODE_MSOS20  0x02u

typedef struct __attribute__((packed)) {
    uint8_t  bRequestType;
    uint8_t  bRequest;
    uint16_t wValue;
    uint16_t wIndex;
    uint16_t wLength;
} usb_setup_req_t;

static __attribute__((aligned(4))) uint8_t s_ep0_buf[USBHS_EP0_SIZE];
static __attribute__((aligned(4))) uint8_t s_ep1_rx_dma[USBHS_HS_PKT_SIZE];
static __attribute__((aligned(4))) uint8_t s_ep1_tx_dma[USBHS_HS_PKT_SIZE];
static __attribute__((aligned(4))) uint8_t s_ep2_tx_dma[USBHS_HS_PKT_SIZE];

volatile uint8_t  g_usb_configured = 0u;
volatile uint8_t  g_usb_is_hs      = 0u;
volatile uint8_t  g_ep1_rx_ready   = 0u;
volatile uint16_t g_ep1_rx_len     = 0u;
uint8_t           g_ep1_rx_buf[512];

static volatile uint8_t  s_ep1_tx_busy = 0u;
static volatile uint8_t  s_ep2_tx_busy = 0u;
static volatile uint8_t  s_setup_req   = 0xFFu;
static volatile uint8_t  s_setup_type  = 0u;
static volatile uint16_t s_setup_len   = 0u;
static volatile uint8_t  s_dev_addr    = 0u;
static volatile uint8_t  s_dev_cfg     = 0u;
static const uint8_t    *s_descr_ptr   = NULL;

/* Device Descriptor: USB 2.10 (required for BOS / WebUSB / MS OS 2.0)
 * VID 0x4348, PID 0x55E0 (matches existing 99-wch-link.rules -> zero sudo on Linux)
 * bcdDevice 0x0200 distinguishes Production App from Bootloader (0x0100)
 */
static const uint8_t k_dev_descr[18] = {
    18, USB_DESCR_TYP_DEVICE,
    0x10, 0x02,                 /* bcdUSB = 2.10 (enables BOS) */
    0xFF, 0x00, 0x00,           /* Vendor Specific */
    USBHS_EP0_SIZE,
    0x48, 0x43,                 /* idVendor  = 0x4348 */
    0xE0, 0x55,                 /* idProduct = 0x55E0 */
    0x00, 0x02,                 /* bcdDevice = 2.00 (Production App) */
    1, 2, 3,                    /* iManufacturer, iProduct, iSerialNumber */
    1
};

static const uint8_t k_qual_descr[10] = {
    10, USB_DESCR_TYP_QUALIF,
    0x10, 0x02,
    0xFF, 0x00, 0x00,
    USBHS_EP0_SIZE,
    1, 0
};

/* High-Speed Configuration Descriptor (512-byte Bulk endpoints)
 * Interface 0: SubClass 0xAC, Protocol 0x02 (AmpCat Production)
 *   EP1 OUT (0x01): Control Commands (512B)
 *   EP1 IN  (0x81): Control Responses (512B)
 *   EP2 IN  (0x82): 10kSPS Stream & Events (512B)
 */
static const uint8_t k_cfg_hs[39] = {
    9, USB_DESCR_TYP_CONFIG, 39, 0, 1, 1, 0, 0x80, 50, /* 100 mA (compatible with bus-powered hubs) */
    9, USB_DESCR_TYP_INTERF, 0, 0, 3, 0xFF, 0xAC, 0x02, 0,
    7, USB_DESCR_TYP_ENDP, 0x01, 0x02, 0x00, 0x02, 0,  /* EP1 OUT 512B */
    7, USB_DESCR_TYP_ENDP, 0x81, 0x02, 0x00, 0x02, 0,  /* EP1 IN  512B */
    7, USB_DESCR_TYP_ENDP, 0x82, 0x02, 0x00, 0x02, 0   /* EP2 IN  512B */
};

/* Full-Speed Configuration Descriptor (64-byte Bulk endpoints) */
static const uint8_t k_cfg_fs[39] = {
    9, USB_DESCR_TYP_CONFIG, 39, 0, 1, 1, 0, 0x80, 50,
    9, USB_DESCR_TYP_INTERF, 0, 0, 3, 0xFF, 0xAC, 0x02, 0,
    7, USB_DESCR_TYP_ENDP, 0x01, 0x02, 64, 0, 0,       /* EP1 OUT 64B */
    7, USB_DESCR_TYP_ENDP, 0x81, 0x02, 64, 0, 0,       /* EP1 IN  64B */
    7, USB_DESCR_TYP_ENDP, 0x82, 0x02, 64, 0, 0        /* EP2 IN  64B */
};

/* MS OS 2.0 Descriptor Set (30 bytes total: 10B Set Header + 20B Compatible ID WINUSB) */
static const uint8_t k_msos20_descr[30] = {
    /* Set Header (10 bytes) */
    0x0A, 0x00,                 /* wLength = 10 */
    0x00, 0x00,                 /* wDescriptorType = MS_OS_20_SET_HEADER_DESCRIPTOR */
    0x00, 0x00, 0x03, 0x06,     /* dwWindowsVersion = Windows 8.1+ (0x06030000) */
    0x1E, 0x00,                 /* wTotalLength = 30 */
    /* Feature Compatible ID Descriptor (20 bytes) */
    0x14, 0x00,                 /* wLength = 20 */
    0x03, 0x00,                 /* wDescriptorType = MS_OS_20_FEATURE_COMPATBLE_ID */
    'W','I','N','U','S','B',0,0,/* CompatibleID = "WINUSB" */
    0,0,0,0,0,0,0,0             /* SubCompatibleID */
};

/* WebUSB Landing Page URL Descriptor: https://78.github.io/ampcat/ */
static const uint8_t k_webusb_url_descr[23] = {
    23,                         /* bLength */
    0x03,                       /* bDescriptorType = WEBUSB_URL */
    0x01,                       /* bScheme = 1 ("https://") */
    '7','8','.','g','i','t','h','u','b','.','i','o','/','a','m','p','c','a','t','/'
};

/* BOS Descriptor: WebUSB Platform Capability + MS OS 2.0 Platform Capability */
static const uint8_t k_bos_descr[57] = {
    /* BOS Header (5 bytes) */
    5, USB_DESCR_TYP_BOS, 57, 0, 2,
    /* WebUSB Platform Capability Descriptor (24 bytes) */
    24, 0x10, 0x05, 0x00,
    /* UUID: 3408b638-09a9-47a0-8bfd-a0768815b665 */
    0x38, 0xB6, 0x08, 0x34, 0xA9, 0x09, 0xA0, 0x47,
    0x8B, 0xFD, 0xA0, 0x76, 0x88, 0x15, 0xB6, 0x65,
    0x00, 0x01,                 /* bcdVersion 1.00 */
    VENDOR_CODE_WEBUSB,         /* bVendorCode */
    0x01,                       /* iLandingPage = 1 (https://78.github.io/ampcat/) */
    /* MS OS 2.0 Platform Capability Descriptor (28 bytes) */
    28, 0x10, 0x05, 0x00,
    /* UUID: d8dd60df-4589-4cc7-9cd2-659d9e648a9f */
    0xDF, 0x60, 0xDD, 0xD8, 0x89, 0x45, 0xC7, 0x4C,
    0x9C, 0xD2, 0x65, 0x9D, 0x9E, 0x64, 0x8A, 0x9F,
    0x00, 0x00, 0x03, 0x06,     /* Windows 8.1+ */
    sizeof(k_msos20_descr), 0,  /* wMSOSDescriptorSetTotalLength */
    VENDOR_CODE_MSOS20,         /* bMS_VendorCode */
    0x00                        /* bAltEnumCode */
};

static const uint8_t k_lang_descr[4] = { 4, USB_DESCR_TYP_STRING, 0x09, 0x04 };

static const uint8_t k_manu_descr[] = {
    14, USB_DESCR_TYP_STRING,
    'A',0,'m',0,'p',0,'C',0,'a',0,'t',0
};

static const uint8_t k_prod_descr[] = {
    32, USB_DESCR_TYP_STRING,
    'A',0,'m',0,'p',0,'C',0,'a',0,'t',0,' ',0,
    'U',0,'S',0,'B',0,'-',0,'C',0,' ',0,'P',0,'M',0
};

static uint8_t s_serial_descr[2 + 16 * 2];
static uint8_t s_other_spd_cfg[sizeof(k_cfg_hs)];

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
    uint16_t maxp = g_usb_is_hs ? USBHS_HS_PKT_SIZE : USBHS_FS_PKT_SIZE;

    USBHSD->ENDP_CONFIG = USBHS_UEP0_T_EN | USBHS_UEP0_R_EN
                        | USBHS_UEP1_T_EN | USBHS_UEP1_R_EN
                        | USBHS_UEP2_T_EN;
    USBHSD->ENDP_TYPE = 0x00000000u;
    USBHSD->BUF_MODE  = 0x00000000u;

    USBHSD->UEP0_MAX_LEN = USBHS_EP0_SIZE;
    USBHSD->UEP1_MAX_LEN = maxp;
    USBHSD->UEP2_MAX_LEN = maxp;

    USBHSD->UEP0_DMA    = (uint32_t)s_ep0_buf;
    USBHSD->UEP1_RX_DMA = (uint32_t)s_ep1_rx_dma;
    USBHSD->UEP1_TX_DMA = (uint32_t)s_ep1_tx_dma;
    USBHSD->UEP2_TX_DMA = (uint32_t)s_ep2_tx_dma;

    USBHSD->UEP0_TX_LEN  = 0u;
    USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
    USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA0;

    USBHSD->UEP1_TX_LEN  = 0u;
    USBHSD->UEP1_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
    USBHSD->UEP1_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA0;

    USBHSD->UEP2_TX_LEN  = 0u;
    USBHSD->UEP2_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;

    s_ep1_tx_busy  = 0u;
    s_ep2_tx_busy  = 0u;
    g_ep1_rx_ready = 0u;
    g_ep1_rx_len   = 0u;
}

void usbhs_app_init(uint8_t clock_from_hse)
{
    build_serial_descriptor();

    RCC_USBCLK48MConfig(RCC_USBCLK48MCLKSource_USBPHY);
    RCC_USBHSPLLCLKConfig(clock_from_hse ? RCC_HSBHSPLLCLKSource_HSE : RCC_HSBHSPLLCLKSource_HSI);
    RCC_USBHSConfig(RCC_USBPLL_Div2);
    RCC_USBHSPLLCKREFCLKConfig(RCC_USBHSPLLCKREFCLK_4M);
    RCC_USBHSPHYPLLALIVEcmd(ENABLE);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBHS, ENABLE);

    g_usb_configured = 0u;
    g_usb_is_hs      = 1u;
    s_dev_addr       = 0u;
    s_dev_cfg        = 0u;

    USBHSD->CONTROL = USBHS_UC_CLR_ALL | USBHS_UC_RESET_SIE;
    for (volatile int i = 0; i < 400; i++) {
        __NOP();
    }
    USBHSD->CONTROL &= (uint8_t)~USBHS_UC_RESET_SIE;

    USBHSD->HOST_CTRL = USBHS_UH_PHY_SUSPENDM;
    /* Enable 480 Mbps High-Speed negotiation (falls back to FS automatically if host is FS) */
    USBHSD->CONTROL = USBHS_UC_DMA_EN | USBHS_UC_INT_BUSY | USBHS_UC_SPEED_HIGH;
    USBHSD->INT_EN  = USBHS_UIE_SETUP_ACT | USBHS_UIE_TRANSFER
                    | USBHS_UIE_BUS_RST   | USBHS_UIE_SUSPEND;
    USBHSD->DEV_AD  = 0u;

    usbhs_endp_init();

    for (volatile int i = 0; i < 1000; i++) {
        __NOP();
    }
    USBHSD->INT_FG = 0xFFu;
    USBHSD->CONTROL |= USBHS_UC_DEV_PU_EN;

    NVIC_EnableIRQ(USBHS_IRQn);
}

void usbhs_app_deinit(void)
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

uint16_t usbhs_app_max_pkt(void)
{
    return g_usb_is_hs ? USBHS_HS_PKT_SIZE : USBHS_FS_PKT_SIZE;
}

void usbhs_app_send_ep1(const uint8_t *data, uint16_t len)
{
    uint16_t maxp = usbhs_app_max_pkt();
    if (len > maxp) {
        len = maxp;
    }
    memcpy(s_ep1_tx_dma, data, len);
    s_ep1_tx_busy = 1u;
    USBHSD->UEP1_TX_LEN  = len;
    USBHSD->UEP1_TX_CTRL = (uint8_t)((USBHSD->UEP1_TX_CTRL & ~USBHS_UEP_T_RES_MASK)
                                     | USBHS_UEP_T_RES_ACK);
}

void usbhs_app_rearm_ep1_rx(void)
{
    g_ep1_rx_ready = 0u;
    USBHSD->UEP1_RX_CTRL = (uint8_t)((USBHSD->UEP1_RX_CTRL & ~USBHS_UEP_R_RES_MASK)
                                     | USBHS_UEP_R_RES_ACK);
}

uint8_t usbhs_app_ep1_tx_busy(void)
{
    return s_ep1_tx_busy;
}

uint8_t usbhs_app_ep2_tx_busy(void)
{
    return s_ep2_tx_busy;
}

uint8_t usbhs_app_send_ep2(const uint8_t *data, uint16_t len)
{
    if (!g_usb_configured || s_ep2_tx_busy) {
        return 0u;
    }
    uint16_t maxp = usbhs_app_max_pkt();
    if (len > maxp) {
        len = maxp;
    }
    memcpy(s_ep2_tx_dma, data, len);
    s_ep2_tx_busy = 1u;
    USBHSD->UEP2_TX_LEN  = len;
    USBHSD->UEP2_TX_CTRL = (uint8_t)((USBHSD->UEP2_TX_CTRL & ~USBHS_UEP_T_RES_MASK)
                                     | USBHS_UEP_T_RES_ACK);
    return 1u;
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
                if ((s_setup_type & USB_REQ_TYP_MASK) == USB_REQ_TYP_STANDARD &&
                    s_setup_req == USB_SET_ADDRESS) {
                    USBHSD->DEV_AD       = s_dev_addr & 0x7Fu;
                    USBHSD->UEP0_TX_LEN  = 0u;
                    USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_NAK;
                    USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK;
                } else if (s_setup_len > 0u && s_descr_ptr != NULL) {
                    uint16_t len = (s_setup_len >= USBHS_EP0_SIZE) ? USBHS_EP0_SIZE : s_setup_len;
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
            } else if (token == USBHS_UIS_TOKEN_OUT) {
                USBHSD->UEP0_TX_LEN  = 0u;
                USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_NAK;
                USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK;
            }
        } else if (endp == 1u) {
            if (token == USBHS_UIS_TOKEN_IN) {
                USBHSD->UEP1_TX_LEN  = 0u;
                USBHSD->UEP1_TX_CTRL = (uint8_t)(((USBHSD->UEP1_TX_CTRL ^ USBHS_UEP_T_TOG_DATA1)
                                                  & ~USBHS_UEP_T_RES_MASK)
                                                 | USBHS_UEP_T_RES_NAK);
                s_ep1_tx_busy = 0u;
            } else if (token == USBHS_UIS_TOKEN_OUT) {
                if (intst & USBHS_UIS_TOG_OK) {
                    uint16_t rxlen = USBHSD->RX_LEN;
                    if (rxlen > sizeof(g_ep1_rx_buf)) {
                        rxlen = sizeof(g_ep1_rx_buf);
                    }
                    memcpy(g_ep1_rx_buf, s_ep1_rx_dma, rxlen);
                    g_ep1_rx_len = rxlen;
                    USBHSD->UEP1_RX_CTRL = (uint8_t)(((USBHSD->UEP1_RX_CTRL ^ USBHS_UEP_R_TOG_DATA1)
                                                      & ~USBHS_UEP_R_RES_MASK)
                                                     | USBHS_UEP_R_RES_NAK);
                    g_ep1_rx_ready = 1u;
                }
            }
        } else if (endp == 2u) {
            if (token == USBHS_UIS_TOKEN_IN) {
                USBHSD->UEP2_TX_LEN  = 0u;
                USBHSD->UEP2_TX_CTRL = (uint8_t)(((USBHSD->UEP2_TX_CTRL ^ USBHS_UEP_T_TOG_DATA1)
                                                  & ~USBHS_UEP_T_RES_MASK)
                                                 | USBHS_UEP_T_RES_NAK);
                s_ep2_tx_busy = 0u;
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

        s_setup_type = req_type;
        s_setup_req  = bReq;
        s_setup_len  = wLength;
        s_descr_ptr  = NULL;

        uint16_t len = 0u;
        uint8_t  err = 0u;

        if ((req_type & USB_REQ_TYP_MASK) == USB_REQ_TYP_VENDOR) {
            if (bReq == VENDOR_CODE_MSOS20 && wIndex == 0x0007u) {
                s_descr_ptr = k_msos20_descr;
                len = sizeof(k_msos20_descr);
            } else if (bReq == VENDOR_CODE_WEBUSB && wIndex == 0x0002u && wValue == 0x0001u) {
                s_descr_ptr = k_webusb_url_descr;
                len = sizeof(k_webusb_url_descr);
            } else {
                err = 1u;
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
        } else if ((req_type & USB_REQ_TYP_MASK) != USB_REQ_TYP_STANDARD) {
            err = 1u;
        } else {
            switch (bReq) {
            case USB_GET_DESCRIPTOR: {
                /* Detect negotiated bus speed on first config request */
                uint8_t spd = USBHSD->SPEED_TYPE & USBHS_USB_SPEED_TYPE;
                g_usb_is_hs = (spd == USBHS_USB_SPEED_HIGH) ? 1u : 0u;

                switch (wValue >> 8) {
                case USB_DESCR_TYP_DEVICE:
                    s_descr_ptr = k_dev_descr;
                    len = sizeof(k_dev_descr);
                    break;
                case USB_DESCR_TYP_CONFIG:
                    s_descr_ptr = g_usb_is_hs ? k_cfg_hs : k_cfg_fs;
                    len = sizeof(k_cfg_hs);
                    break;
                case USB_DESCR_TYP_QUALIF:
                    s_descr_ptr = k_qual_descr;
                    len = sizeof(k_qual_descr);
                    break;
                case USB_DESCR_TYP_SPEED:
                    memcpy(s_other_spd_cfg, g_usb_is_hs ? k_cfg_fs : k_cfg_hs, sizeof(s_other_spd_cfg));
                    s_other_spd_cfg[1] = USB_DESCR_TYP_SPEED;
                    s_descr_ptr = s_other_spd_cfg;
                    len = sizeof(s_other_spd_cfg);
                    break;
                case USB_DESCR_TYP_BOS:
                    s_descr_ptr = k_bos_descr;
                    len = sizeof(k_bos_descr);
                    break;
                case USB_DESCR_TYP_STRING:
                    switch (wValue & 0xFFu) {
                    case 0: s_descr_ptr = k_lang_descr;   len = sizeof(k_lang_descr);   break;
                    case 1: s_descr_ptr = k_manu_descr;   len = sizeof(k_manu_descr);   break;
                    case 2: s_descr_ptr = k_prod_descr;   len = sizeof(k_prod_descr);   break;
                    case 3: s_descr_ptr = s_serial_descr; len = sizeof(s_serial_descr); break;
                    default: err = 1u; break;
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
            }

            case USB_SET_ADDRESS:
                s_dev_addr = (uint8_t)(wValue & 0x7Fu);
                len = 0u;
                break;

            case USB_GET_CONFIGURATION:
                s_ep0_buf[0] = s_dev_cfg;
                len = (wLength >= 1u) ? 1u : 0u;
                s_setup_len = 0u;
                break;

            case USB_SET_CONFIGURATION: {
                s_dev_cfg = (uint8_t)(wValue & 0xFFu);
                g_usb_is_hs = ((USBHSD->SPEED_TYPE & USBHS_USB_SPEED_TYPE) == USBHS_USB_SPEED_HIGH) ? 1u : 0u;
                uint16_t maxp = g_usb_is_hs ? USBHS_HS_PKT_SIZE : USBHS_FS_PKT_SIZE;
                USBHSD->UEP1_MAX_LEN = maxp;
                USBHSD->UEP2_MAX_LEN = maxp;
                USBHSD->UEP1_TX_LEN  = 0u;
                USBHSD->UEP1_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
                USBHSD->UEP1_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA0;
                USBHSD->UEP2_TX_LEN  = 0u;
                USBHSD->UEP2_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
                s_ep1_tx_busy  = 0u;
                s_ep2_tx_busy  = 0u;
                g_ep1_rx_ready = 0u;
                g_usb_configured = (s_dev_cfg != 0u) ? 1u : 0u;
                len = 0u;
                break;
            }

            case USB_CLEAR_FEATURE:
                if ((req_type & USB_REQ_RECIP_MASK) == USB_REQ_RECIP_ENDP && wValue == 0u) {
                    uint8_t ep = (uint8_t)(wIndex & 0xFFu);
                    if (ep == 0x81u) {
                        USBHSD->UEP1_TX_LEN  = 0u;
                        USBHSD->UEP1_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
                        s_ep1_tx_busy = 0u;
                    } else if (ep == 0x01u) {
                        USBHSD->UEP1_RX_CTRL = USBHS_UEP_R_RES_ACK | USBHS_UEP_R_TOG_DATA0;
                        g_ep1_rx_ready = 0u;
                    } else if (ep == 0x82u) {
                        USBHSD->UEP2_TX_LEN  = 0u;
                        USBHSD->UEP2_TX_CTRL = USBHS_UEP_T_RES_NAK | USBHS_UEP_T_TOG_DATA0;
                        s_ep2_tx_busy = 0u;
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
                    uint8_t ep = (uint8_t)(wIndex & 0xFFu);
                    if (ep == 0x81u) {
                        USBHSD->UEP1_TX_CTRL = (uint8_t)((USBHSD->UEP1_TX_CTRL & ~USBHS_UEP_T_RES_MASK) | USBHS_UEP_T_RES_STALL);
                    } else if (ep == 0x01u) {
                        USBHSD->UEP1_RX_CTRL = (uint8_t)((USBHSD->UEP1_RX_CTRL & ~USBHS_UEP_R_RES_MASK) | USBHS_UEP_R_RES_STALL);
                    } else if (ep == 0x82u) {
                        USBHSD->UEP2_TX_CTRL = (uint8_t)((USBHSD->UEP2_TX_CTRL & ~USBHS_UEP_T_RES_MASK) | USBHS_UEP_T_RES_STALL);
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
                    uint8_t ep = (uint8_t)(wIndex & 0xFFu);
                    if ((ep == 0x81u && (USBHSD->UEP1_TX_CTRL & USBHS_UEP_T_RES_MASK) == USBHS_UEP_T_RES_STALL) ||
                        (ep == 0x01u && (USBHSD->UEP1_RX_CTRL & USBHS_UEP_R_RES_MASK) == USBHS_UEP_R_RES_STALL) ||
                        (ep == 0x82u && (USBHSD->UEP2_TX_CTRL & USBHS_UEP_T_RES_MASK) == USBHS_UEP_T_RES_STALL)) {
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
        g_usb_is_hs      = ((USBHSD->SPEED_TYPE & USBHS_USB_SPEED_TYPE) == USBHS_USB_SPEED_HIGH) ? 1u : 0u;
        USBHSD->DEV_AD   = 0u;
        usbhs_endp_init();
        USBHSD->INT_FG   = USBHS_UIF_BUS_RST;
    } else if (intflag & USBHS_UIF_SUSPEND) {
        USBHSD->INT_FG = USBHS_UIF_SUSPEND;
    } else {
        USBHSD->INT_FG = intflag;
    }
}
