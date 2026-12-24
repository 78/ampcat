#ifndef __AMPCAT_PROTOCOL_H__
#define __AMPCAT_PROTOCOL_H__

#include <stdint.h>

#define AMPCAT_FW_VERSION       0x0103u  /* v1.03 */
#define AMPCAT_HW_VERSION       0x0100u  /* v1.0 (4L-I P70B) */

/* Control packet framing on EP1 OUT (0x01) / EP1 IN (0x81) */
#define CTRL_REQ_M0             0xAAu
#define CTRL_REQ_M1             0x55u
#define CTRL_RSP_M0             0xAAu
#define CTRL_RSP_M1             0x56u

/* Control Command IDs */
#define CMD_GET_INFO            0x01u
#define CMD_GET_BLACKBOX        0x02u
#define CMD_SET_STREAM          0x03u
#define CMD_CALIBRATE_ZERO      0x04u
#define CMD_CALIBRATE_GAIN      0x05u
#define CMD_SET_LED             0x06u
#define CMD_CLEAR_BLACKBOX      0x07u
#define CMD_SET_VOUT_MODE       0x08u
#define CMD_PULSE_COLD_REBOOT   0x09u
#define CMD_SET_OCP_CONFIG      0x0Au
#define CMD_SET_DATA_MUX        0x0Bu
#define CMD_UART_TX_DATA        0x0Cu
#define CMD_SET_RANGE_MODE      0x0Du
#define CMD_RESET_CAL           0x0Eu
#define CMD_GET_ADC_BLOCK       0x0Fu  /* USB HS only, next complete 1 ms DMA half */
#define CMD_ENTER_BOOTLOADER    0xF0u

/* Status codes */
#define STATUS_OK               0x00u
#define STATUS_ERR_BAD_CMD      0x01u
#define STATUS_ERR_PARAM        0x02u
#define STATUS_ERR_DISCHARGE    0x03u
#define STATUS_ERR_FAULT        0x04u
#define STATUS_ERR_FLASH        0x05u

/* Power output modes */
#define VOUT_OFF                0u
#define VOUT_3V3_LDO            1u
#define VOUT_3V7_LIPO           2u
#define VOUT_5V0_SW             3u

/* Shunt range modes */
#define RANGE_UA                0u  /* 100R */
#define RANGE_MA                1u  /* 1R   */
#define RANGE_A                 2u  /* 20mR */
#define RANGE_AUTO              0xFFu

/* Data mux modes */
#define MUX_HIZ                 0u
#define MUX_USB20               1u
#define MUX_UART4               2u

/* Cold-socket attach states */
#define ATTACH_OPEN             0u  /* (CC=0, SBU=1) */
#define ATTACH_USBC             1u  /* (CC=1, SBU=1) */
#define ATTACH_CATTAIL          2u  /* (CC=0, SBU=0) */
#define ATTACH_FAULT            3u  /* (CC=1, SBU=0) */

/* Stream modes */
#define STREAM_OFF              0u
#define STREAM_1KSPS            1u
#define STREAM_10KSPS           2u

/* EP2 IN (0x82) Async Packet Magics */
#define PKT_MAGIC_STREAM        0xAC01u
#define PKT_MAGIC_EVENT         0xAC04u

#define EVENT_UART_RX           0u
#define EVENT_SYSTEM            1u

typedef struct __attribute__((packed)) {
    uint16_t magic;        /* 0xAC01 */
    uint16_t seq;
    uint32_t timestamp_ms;
    uint16_t sample_rate;  /* 1000 or 10000 */
    uint16_t vbus_mv;
    uint16_t vdda_mv;
    uint8_t  flags;        /* [1:0]=vout [3:2]=mux [5:4]=attach [6]=ocp_trip [7]=range_lock */
    uint8_t  count;        /* number of samples (<= 100) */
    /* Followed by:
     *   int32_t i_100na[count]          (4 * count bytes)
     *   uint8_t range_packed[(count+3)/4] (2 bits per sample: 0=uA, 1=mA, 2=A)
     *   v1.02+ uint8_t settling[(count+7)/8] (LSB first, includes range-switch interpolation)
     */
} ampcat_stream_hdr_t;

typedef struct __attribute__((packed)) {
    uint16_t magic;        /* 0xAC04 */
    uint16_t seq;
    uint32_t timestamp_ms;
    uint8_t  event_type;   /* 0=UART4_RX, 1=SYSTEM_EVENT */
    uint8_t  data_len;
    /* Followed by payload[data_len] */
} ampcat_event_hdr_t;

/* 10-minute Blackbox: 600 x 8 bytes = 4800 bytes
 * Encoded current (uint16_t):
 *   bits[15:14] = scale: 0 -> 0.1 uA/LSB, 1 -> 10 uA/LSB, 2 -> 1 mA/LSB
 *   bits[13:0]  = mantissa (0..16383)
 */
#define BLACKBOX_SECONDS        600u

typedef struct __attribute__((packed)) {
    uint16_t min_enc;
    uint16_t avg_enc;
    uint16_t max_enc;
    uint16_t vbus_mv;
} ampcat_bb_entry_t;

/* Calibration stored in last 4 KB page (0x0801F000) */
#define CAL_MAGIC               0x43414C31u  /* "CAL1" */

typedef struct {
    uint32_t magic;
    uint32_t version;
    float    zero_low_mv;   /* offset relative to VBIAS_88MV */
    float    zero_mid_mv;
    float    zero_high_mv;
    float    gain_low;      /* multiplier (1.0 nominal) */
    float    gain_mid;
    float    gain_high;
    float    gain_vbus;
    uint32_t crc32;
} ampcat_cal_t;

#endif
