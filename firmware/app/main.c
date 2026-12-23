#include "boot_shared.h"
#include "protocol.h"
#include "measurement.h"
#include "stream_queue.h"
#include "usbhs_app.h"
#include "ch32v30x.h"
#include <string.h>

extern uint8_t g_clock_from_hse;

/* ---------------- Free-Running 64-bit SysTick @ HCLK/8 = 12 MHz ---------------- */
static void systick_init(void)
{
    SysTick->CTLR = 0u;
    SysTick->SR   = 0u;
    SysTick->CNT  = 0u;
    SysTick->CMP  = 0xFFFFFFFFFFFFFFFFULL;
    SysTick->CTLR = (1u << 0);
}

static uint64_t systick_cnt(void)
{
    volatile uint32_t *p = (volatile uint32_t *)&SysTick->CNT;
    uint32_t hi1, lo, hi2;
    do {
        hi1 = p[1];
        lo  = p[0];
        hi2 = p[1];
    } while (hi1 != hi2);
    return ((uint64_t)hi1 << 32) | (uint64_t)lo;
}

static uint32_t millis(void)
{
    return (uint32_t)(systick_cnt() / 12000ULL);
}

static void delay_ms(uint32_t ms)
{
    uint64_t target = systick_cnt() + (uint64_t)ms * 12000ULL;
    while (systick_cnt() < target) {
    }
}

/* ---------------- CRC32 ---------------- */
static uint32_t crc32_calc(const uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

/* ---------------- Hardware SPI2 WS2812B-2020-V6 Driver (PB15) ---------------- */
static void ws2812_spi2_init(void)
{
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_SPI2, ENABLE);

    GPIO_InitTypeDef gpio = {0};
    gpio.GPIO_Pin   = GPIO_Pin_15;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode  = GPIO_Mode_AF_PP;
    GPIO_Init(GPIOB, &gpio);

    SPI_InitTypeDef spi = {0};
    spi.SPI_Direction         = SPI_Direction_1Line_Tx;
    spi.SPI_Mode              = SPI_Mode_Master;
    spi.SPI_DataSize          = SPI_DataSize_8b;
    spi.SPI_CPOL              = SPI_CPOL_Low;
    spi.SPI_CPHA              = SPI_CPHA_1Edge;
    spi.SPI_NSS               = SPI_NSS_Soft;
    spi.SPI_BaudRatePrescaler = SPI_BaudRatePrescaler_16; /* 48 MHz / 16 = 3.0 MHz */
    spi.SPI_FirstBit          = SPI_FirstBit_MSB;
    spi.SPI_CRCPolynomial     = 7;
    SPI_Init(SPI2, &spi);
    SPI_Cmd(SPI2, ENABLE);
}

static void spi2_tx_byte(uint8_t b)
{
    while (SPI_I2S_GetFlagStatus(SPI2, SPI_I2S_FLAG_TXE) == RESET) {
    }
    SPI_I2S_SendData(SPI2, b);
}

static void ws2812_send_byte(uint8_t val)
{
    for (int shift = 6; shift >= 0; shift -= 2) {
        uint8_t nib1 = ((val >> (shift + 1)) & 1u) ? 0x0Cu : 0x08u;
        uint8_t nib0 = ((val >> shift) & 1u) ? 0x0Cu : 0x08u;
        spi2_tx_byte((uint8_t)((nib1 << 4) | nib0));
    }
}

static void ws2812_set_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    for (int i = 0; i < 120; i++) {
        spi2_tx_byte(0x00);
    }
    ws2812_send_byte(g);
    ws2812_send_byte(r);
    ws2812_send_byte(b);
    for (int i = 0; i < 120; i++) {
        spi2_tx_byte(0x00);
    }
    while (SPI_I2S_GetFlagStatus(SPI2, SPI_I2S_FLAG_BSY) == SET) {
    }
}

/* ---------------- Global Runtime State ---------------- */
static ampcat_cal_t s_cal;
static uint8_t      s_cal_valid = 0u;
static int16_t      s_adc_cal_val = 0;

static volatile uint8_t  s_vout_mode    = VOUT_OFF;
static volatile uint8_t  s_auto_policy  = 1u;
static volatile uint8_t  s_range_mode   = RANGE_UA;
static volatile uint8_t  s_range_lock   = RANGE_AUTO;
static volatile uint8_t  s_mux_mode     = MUX_HIZ;
static volatile uint8_t  s_attach_state = ATTACH_OPEN;
static volatile uint8_t  s_stream_mode  = STREAM_OFF;

static volatile uint8_t  s_ocp_enabled  = 1u;
static volatile uint8_t  s_ocp_tripped  = 0u;
static volatile uint16_t s_ocp_limit_ma = 3000u;
static volatile uint16_t s_ocp_delay_ms = 2u;
static volatile uint32_t s_ocp_over_cnt = 0u;

static uint32_t s_uart_baud     = 115200u;
static uint8_t  s_led_bright    = 0u; /* quiet default: 0% (no light pollution; alerts still gently blink) */
static uint8_t  s_led_override  = 0u;
static uint8_t  s_led_man_r     = 0u;
static uint8_t  s_led_man_g     = 0u;
static uint8_t  s_led_man_b     = 3u;
static uint8_t  s_pending_bl    = 0u;

/* Live filtered telemetry (updated every 1 ms by DMA ISR) */
static volatile float    s_vdda_v       = 3.300f;
static volatile uint16_t s_vdda_mv      = 3300u;
static volatile uint16_t s_vbus_mv      = 0u;
static volatile int32_t  s_latest_i_100na = 0;
static volatile float    s_last_raw_mv[6]; /* ilow, imid, ihigh, vadc, vref, vbias */

/* ---------------- Event Ring Queue (System + UART4 -> EP2 IN 0xAC04) ---------------- */
#define EVT_Q_SLOTS     8u
#define EVT_MAX_PAYLOAD 180u

typedef struct {
    uint32_t ts_ms;
    uint8_t  type;
    uint8_t  len;
    uint8_t  data[EVT_MAX_PAYLOAD];
} evt_slot_t;

static evt_slot_t        s_evt_q[EVT_Q_SLOTS];
static volatile uint8_t  s_evt_head = 0u;
static volatile uint8_t  s_evt_tail = 0u;
static volatile uint16_t s_evt_seq  = 0u;

static void push_event(uint8_t type, const uint8_t *data, uint8_t len)
{
    uint8_t next = (uint8_t)((s_evt_head + 1u) % EVT_Q_SLOTS);
    if (next == s_evt_tail) {
        return; /* full */
    }
    if (len > EVT_MAX_PAYLOAD) {
        len = EVT_MAX_PAYLOAD;
    }
    evt_slot_t *slot = &s_evt_q[s_evt_head];
    slot->ts_ms = millis();
    slot->type  = type;
    slot->len   = len;
    memcpy(slot->data, data, len);
    s_evt_head = next;
}

static void push_sys_event(const char *msg)
{
    size_t n = strlen(msg);
    if (n > EVT_MAX_PAYLOAD) {
        n = EVT_MAX_PAYLOAD;
    }
    push_event(EVENT_SYSTEM, (const uint8_t *)msg, (uint8_t)n);
}

/* ---------------- 10-Minute On-Chip Blackbox (600 s x 8 B = 4800 B) ---------------- */
static ampcat_bb_entry_t s_bb_ring[BLACKBOX_SECONDS];
static volatile uint16_t s_bb_head  = 0u;
static volatile uint16_t s_bb_count = 0u;

static int32_t  s_bb_sec_min  = 0x7FFFFFFF;
static int32_t  s_bb_sec_max  = 0;
static int64_t  s_bb_sec_sum  = 0;
static uint32_t s_bb_vbus_sum = 0u;
static uint16_t s_bb_sec_n    = 0u;

static uint16_t encode_current_100na(int32_t i_100na)
{
    if (i_100na < 0) {
        i_100na = 0;
    }
    uint32_t u = (uint32_t)i_100na;
    if (u <= 16383u) {
        return (uint16_t)u; /* scale 0: 0.1 uA/LSB (0..1638.3 uA) */
    }
    uint32_t s1 = (u + 50u) / 100u; /* 10 uA/LSB */
    if (s1 <= 16383u) {
        return (uint16_t)(0x4000u | s1); /* scale 1: 0..163.83 mA */
    }
    uint32_t s2 = (u + 5000u) / 10000u; /* 1 mA/LSB */
    if (s2 > 16383u) {
        s2 = 16383u;
    }
    return (uint16_t)(0x8000u | s2); /* scale 2: 0..16.383 A */
}

/* ---------------- Stream Double-Buffer (EP2 IN 0xAC01) ---------------- */
#define STREAM_MAX_HS_SAMPLES  100u
#define STREAM_MAX_FS_SAMPLES  10u

static __attribute__((aligned(4))) uint8_t s_stream_buf[2][512];
static stream_queue_t s_stream_queue;
static volatile uint16_t s_stream_ready_len[2] = {0u, 0u};

static uint8_t  s_cur_pkt_cnt   = 0u;
static uint32_t s_cur_pkt_ts    = 0u;
static uint32_t s_cur_pkt_vsum  = 0u;
static int64_t  s_decim_isum    = 0;
static uint8_t  s_decim_cnt     = 0u;
static uint8_t  s_decim_rmax    = 0u;
static uint8_t  s_decim_settling = 0u;

static void stream_reset(uint8_t mode)
{
    __disable_irq();
    s_stream_mode = mode;
    s_decim_settling = 0u;
    stream_queue_reset(&s_stream_queue);
    s_cur_pkt_cnt     = 0u;
    s_cur_pkt_vsum    = 0u;
    s_decim_isum      = 0;
    s_decim_cnt       = 0u;
    s_decim_rmax      = 0u;
    __enable_irq();
}

static uint8_t make_status_flags(void)
{
    return (uint8_t)((s_vout_mode & 0x03u)
                   | ((s_mux_mode & 0x03u) << 2)
                   | ((s_attach_state & 0x03u) << 4)
                   | (s_ocp_tripped ? (1u << 6) : 0u)
                   | (s_range_lock != RANGE_AUTO ? (1u << 7) : 0u));
}

static void stream_push_point(int32_t i_100na, uint8_t rng, uint16_t vbus_mv, uint16_t rate, uint8_t settling)
{
    if (!stream_writable(&s_stream_queue)) return;
    uint8_t idx = s_stream_queue.write_idx;
    uint8_t target_cnt;
    if (g_usb_is_hs) {
        target_cnt = (rate == 10000u) ? 100u : 50u;
    } else {
        target_cnt = STREAM_MAX_FS_SAMPLES; /* 16 + 40 + 3 + 2 = 61 B <= 64 B */
    }

    uint8_t *buf = s_stream_buf[idx];
    const uint16_t range_bytes = (target_cnt + 3u) / 4u;
    const uint16_t quality_bytes = (target_cnt + 7u) / 8u;
    if (s_cur_pkt_cnt == 0u) {
        s_cur_pkt_ts   = millis();
        s_cur_pkt_vsum = 0u;
        memset(buf + sizeof(ampcat_stream_hdr_t) + target_cnt * 4u, 0, range_bytes + quality_bytes);
    }

    int32_t *samples = (int32_t *)(buf + sizeof(ampcat_stream_hdr_t));
    uint8_t *ranges  = buf + sizeof(ampcat_stream_hdr_t) + target_cnt * 4u;

    if (settling) ranges[range_bytes + (s_cur_pkt_cnt >> 3)] |= 1u << (s_cur_pkt_cnt & 7u);
    samples[s_cur_pkt_cnt] = i_100na;
    ranges[s_cur_pkt_cnt >> 2] |= (uint8_t)((rng & 0x03u) << ((s_cur_pkt_cnt & 3u) * 2u));
    s_cur_pkt_vsum += vbus_mv;
    s_cur_pkt_cnt++;

    if (s_cur_pkt_cnt >= target_cnt) {
        ampcat_stream_hdr_t *hdr = (ampcat_stream_hdr_t *)buf;
        hdr->magic        = PKT_MAGIC_STREAM;
        hdr->seq          = s_stream_queue.seq++;
        hdr->timestamp_ms = s_cur_pkt_ts;
        hdr->sample_rate  = rate;
        hdr->vbus_mv      = (uint16_t)(s_cur_pkt_vsum / target_cnt);
        hdr->vdda_mv      = s_vdda_mv;
        hdr->flags        = make_status_flags();
        hdr->count        = target_cnt;

        s_stream_ready_len[idx] = (uint16_t)(sizeof(ampcat_stream_hdr_t)
                                             + target_cnt * 4u
                                             + range_bytes + quality_bytes);
        stream_publish(&s_stream_queue);
        s_cur_pkt_cnt       = 0u;
    }
}

/* ---------------- Low-Level Hardware Controls ---------------- */
static inline void apply_range_hw(uint8_t range)
{
    s_range_mode = range;
    if (range == RANGE_UA) {
        GPIOB->BCR = GPIO_Pin_10 | GPIO_Pin_11;
    } else if (range == RANGE_MA) {
        GPIOB->BSHR = GPIO_Pin_10;
        GPIOB->BCR  = GPIO_Pin_11;
    } else {
        GPIOB->BSHR = GPIO_Pin_11;
        GPIOB->BCR  = GPIO_Pin_10;
    }
}

/* ---------------- UART4 (PC10 TX / PC11 RX) ---------------- */
#define UART_RX_RING_SZ 512u
static volatile uint8_t  s_uart_rx_ring[UART_RX_RING_SZ];
static volatile uint16_t s_uart_rx_head = 0u;
static volatile uint16_t s_uart_rx_tail = 0u;
static uint8_t           s_uart_enabled = 0u;

static void uart4_deinit(void)
{
    NVIC_DisableIRQ(UART4_IRQn);
    USART_Cmd(UART4, DISABLE);
    USART_ITConfig(UART4, USART_IT_RXNE, DISABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_UART4, DISABLE);
    GPIO_InitTypeDef gpio = {0};
    gpio.GPIO_Pin  = GPIO_Pin_10 | GPIO_Pin_11;
    gpio.GPIO_Mode = GPIO_Mode_AIN;
    GPIO_Init(GPIOC, &gpio);
    s_uart_enabled = 0u;
}

static void uart4_init(uint32_t baud)
{
    if (baud < 1200u || baud > 2000000u) {
        baud = 115200u;
    }
    s_uart_baud = baud;
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_UART4, ENABLE);

    GPIO_InitTypeDef gpio = {0};
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Pin   = GPIO_Pin_10; /* UART4_TX */
    gpio.GPIO_Mode  = GPIO_Mode_AF_PP;
    GPIO_Init(GPIOC, &gpio);

    gpio.GPIO_Pin   = GPIO_Pin_11; /* UART4_RX */
    gpio.GPIO_Mode  = GPIO_Mode_IPU;
    GPIO_Init(GPIOC, &gpio);

    USART_InitTypeDef u = {0};
    u.USART_BaudRate            = baud;
    u.USART_WordLength          = USART_WordLength_8b;
    u.USART_StopBits            = USART_StopBits_1;
    u.USART_Parity              = USART_Parity_No;
    u.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    u.USART_Mode                = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(UART4, &u);
    USART_ITConfig(UART4, USART_IT_RXNE, ENABLE);
    USART_Cmd(UART4, ENABLE);
    NVIC_EnableIRQ(UART4_IRQn);
    s_uart_enabled = 1u;
}

void UART4_IRQHandler(void) __attribute__((interrupt("machine")));
void UART4_IRQHandler(void)
{
    if (USART_GetITStatus(UART4, USART_IT_RXNE) != RESET) {
        uint8_t ch = (uint8_t)(UART4->DATAR & 0xFFu);
        uint16_t next = (uint16_t)((s_uart_rx_head + 1u) % UART_RX_RING_SZ);
        if (next != s_uart_rx_tail) {
            s_uart_rx_ring[s_uart_rx_head] = ch;
            s_uart_rx_head = next;
        }
    }
}

static void apply_mux(uint8_t mux, uint32_t baud)
{
    if (mux > MUX_UART4) {
        return;
    }
    /* Isolate data lines first */
    GPIO_SetBits(GPIOD, GPIO_Pin_2); /* USB_OE_N = 1 -> Hi-Z */

    if (mux != MUX_UART4 && s_uart_enabled) {
        uart4_deinit();
    }

    s_mux_mode = mux;
    if (mux == MUX_HIZ) {
        GPIO_ResetBits(GPIOC, GPIO_Pin_8);
    } else if (mux == MUX_USB20) {
        GPIO_ResetBits(GPIOC, GPIO_Pin_8); /* USB_SEL = 0 */
        delay_ms(1);
        GPIO_ResetBits(GPIOD, GPIO_Pin_2); /* USB_OE_N = 0 */
    } else if (mux == MUX_UART4) {
        uart4_init(baud ? baud : s_uart_baud);
        GPIO_SetBits(GPIOC, GPIO_Pin_8);   /* USB_SEL = 1 */
        delay_ms(1);
        GPIO_ResetBits(GPIOD, GPIO_Pin_2); /* USB_OE_N = 0 */
    }
}

/* Break-Before-Make Power Switcher with VBUS_SW < 0.20 V Discharge Verification */
static uint8_t apply_power(uint8_t mode)
{
    if (mode > VOUT_5V0_SW) {
        return STATUS_ERR_PARAM;
    }
    if (s_attach_state == ATTACH_FAULT && mode != VOUT_OFF) {
        return STATUS_ERR_FAULT;
    }
    /* Standard USB-C devices only allow OFF or 5.0V (lock out 3.3V/3.7V LDO) */
    if (s_attach_state == ATTACH_USBC && (mode == VOUT_3V3_LDO || mode == VOUT_3V7_LIPO)) {
        return STATUS_ERR_PARAM;
    }
    if (mode == s_vout_mode && !s_ocp_tripped) {
        return STATUS_OK;
    }

    /* Step A: Cut both rails, engage hardware QOD (U13 NOR -> Q5 + 1k) */
    if (mode == VOUT_OFF && s_attach_state == ATTACH_CATTAIL) {
        /* Isolate UART4 before cutting Cat-Tail power to prevent TX back-powering */
        apply_mux(MUX_HIZ, 0u);
    }
    __disable_irq();
    GPIOB->BCR = GPIO_Pin_12 | GPIO_Pin_13 | GPIO_Pin_14;
    s_vout_mode    = VOUT_OFF;
    s_ocp_tripped  = 0u;
    s_ocp_over_cnt = 0u;
    __enable_irq();

    if (mode == VOUT_OFF) {
        return STATUS_OK;
    }

    /* Keep Q2 ON during discharge & turn-on inrush to protect low-current shunts */
    if (s_range_lock == RANGE_AUTO) {
        apply_range_hw(RANGE_A);
    }

    /* Step B: Wait for VBUS_SW < 200 mV continuously for 20 ms (max 600 ms) */
    uint32_t t0 = millis();
    uint32_t low_since = 0u;
    while ((millis() - t0) < 600u) {
        if (s_vbus_mv < 200u) {
            if (low_since == 0u) {
                low_since = millis();
            } else if ((millis() - low_since) >= 20u) {
                break;
            }
        } else {
            low_since = 0u;
        }
        delay_ms(1);
    }
    if (low_since == 0u || (millis() - low_since) < 20u) {
        push_sys_event("[PWR] Discharge timeout -> stay OFF");
        return STATUS_ERR_DISCHARGE;
    }

    /* Step C: Enable requested rail */
    if (mode == VOUT_3V3_LDO) {
        GPIO_ResetBits(GPIOB, GPIO_Pin_14);
        delay_ms(1);
        GPIO_SetBits(GPIOB, GPIO_Pin_13);
    } else if (mode == VOUT_3V7_LIPO) {
        GPIO_SetBits(GPIOB, GPIO_Pin_14);
        delay_ms(1);
        GPIO_SetBits(GPIOB, GPIO_Pin_13);
    } else if (mode == VOUT_5V0_SW) {
        GPIO_ResetBits(GPIOB, GPIO_Pin_14);
        GPIO_SetBits(GPIOB, GPIO_Pin_12);
    }
    s_vout_mode = mode;
    if (s_attach_state == ATTACH_CATTAIL && s_mux_mode == MUX_HIZ) {
        /* Auto-enable UART4 once user explicitly powers up Cat-Tail probe */
        apply_mux(MUX_UART4, s_uart_baud);
    }
    return STATUS_OK;
}

/* ---------------- 10 kSPS 6-Channel ADC1 + DMA1_Ch1 + TIM3 ---------------- */
#define ADC_HALF_FRAMES  10u  /* 10 frames x 100 us = 1.0 ms per half-transfer ISR */
#define ADC_CH_COUNT     6u

static volatile uint16_t s_adc_dma_buf[2][ADC_HALF_FRAMES][ADC_CH_COUNT];
static volatile uint8_t  s_range_blanking  = 0u;
static volatile uint8_t  s_blank_downrange = 0u;
static volatile uint16_t s_downrange_cnt   = 0u;
static volatile int32_t  s_hold_i_100na    = 0;
static float             s_vbias_adc       = 0.0f;

/* Diagnostics: the ISR publishes one coherent block only on request.
 * ADC codes include MCU calibration only, before bias and shunt gain. */
typedef struct {
    uint32_t time_ms;
    uint8_t ranks, frames, range, blank;
    float bias_code, mv_per_code, zero_mid_mv, gain_mid;
    uint16_t codes[ADC_HALF_FRAMES][ADC_CH_COUNT];
} adc_snapshot_t;
_Static_assert(sizeof(adc_snapshot_t) == 24 + 2 * ADC_HALF_FRAMES * ADC_CH_COUNT, "ADC wire layout");
static volatile adc_snapshot_t s_snapshot;
static volatile uint8_t s_snapshot_pending;

static void adc_dma_tim3_init(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_ADC1, ENABLE);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_DMA1, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM3, ENABLE);
    RCC_ADCCLKConfig(RCC_PCLK2_Div8); /* 96 MHz / 8 = 12 MHz */

    /* Analog inputs */
    GPIO_InitTypeDef gpio = {0};
    gpio.GPIO_Mode = GPIO_Mode_AIN;
    gpio.GPIO_Pin  = GPIO_Pin_1 | GPIO_Pin_4 | GPIO_Pin_5 | GPIO_Pin_6 | GPIO_Pin_7;
    GPIO_Init(GPIOA, &gpio);
    gpio.GPIO_Pin  = GPIO_Pin_2 | GPIO_Pin_3 | GPIO_Pin_9;
    GPIO_Init(GPIOC, &gpio);

    /* Calibrate ADC1 */
    ADC_DeInit(ADC1);
    ADC_InitTypeDef adc = {0};
    adc.ADC_Mode               = ADC_Mode_Independent;
    adc.ADC_ScanConvMode       = ENABLE;
    adc.ADC_ContinuousConvMode = DISABLE;
    adc.ADC_ExternalTrigConv   = ADC_ExternalTrigConv_T3_TRGO;
    adc.ADC_DataAlign          = ADC_DataAlign_Right;
    adc.ADC_NbrOfChannel       = ADC_CH_COUNT;
    ADC_Init(ADC1, &adc);

    /* Rank order in the ADC snapshot: I_LOW, I_MID, I_HIGH, VBUS, VREF, VBIAS. */
    static const uint8_t channels[ADC_CH_COUNT] = {
        ADC_Channel_12, ADC_Channel_13, ADC_Channel_4, ADC_Channel_5, ADC_Channel_6, ADC_Channel_7
    };
    for (uint8_t i = 0; i < ADC_CH_COUNT; ++i) {
        ADC_RegularChannelConfig(ADC1, channels[i], i + 1u, ADC_SampleTime_28Cycles5);
    }

    ADC_DMACmd(ADC1, ENABLE);
    ADC_Cmd(ADC1, ENABLE);

    ADC_BufferCmd(ADC1, DISABLE);
    ADC_ResetCalibration(ADC1);
    while (ADC_GetResetCalibrationStatus(ADC1)) {
    }
    ADC_StartCalibration(ADC1);
    while (ADC_GetCalibrationStatus(ADC1)) {
    }
    s_adc_cal_val = Get_CalibrationValue(ADC1);

    /* DMA1 Channel1 circular ping-pong buffer */
    DMA_DeInit(DMA1_Channel1);
    DMA_InitTypeDef dma = {0};
    dma.DMA_PeripheralBaseAddr = (uint32_t)&ADC1->RDATAR;
    dma.DMA_MemoryBaseAddr     = (uint32_t)s_adc_dma_buf;
    dma.DMA_DIR                = DMA_DIR_PeripheralSRC;
    dma.DMA_BufferSize         = 2u * ADC_HALF_FRAMES * ADC_CH_COUNT;
    dma.DMA_PeripheralInc      = DMA_PeripheralInc_Disable;
    dma.DMA_MemoryInc          = DMA_MemoryInc_Enable;
    dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
    dma.DMA_MemoryDataSize     = DMA_MemoryDataSize_HalfWord;
    dma.DMA_Mode               = DMA_Mode_Circular;
    dma.DMA_Priority           = DMA_Priority_VeryHigh;
    dma.DMA_M2M                = DMA_M2M_Disable;
    DMA_Init(DMA1_Channel1, &dma);

    DMA_ITConfig(DMA1_Channel1, DMA_IT_HT | DMA_IT_TC, ENABLE);
    DMA_Cmd(DMA1_Channel1, ENABLE);
    NVIC_EnableIRQ(DMA1_Channel1_IRQn);

    ADC_ExternalTrigConvCmd(ADC1, ENABLE);

    /* TIM3 @ 96 MHz -> 10.000 kHz TRGO (100 us period) */
    TIM_TimeBaseInitTypeDef tim = {0};
    tim.TIM_Prescaler     = 96u - 1u;  /* 1 MHz */
    tim.TIM_CounterMode   = TIM_CounterMode_Up;
    tim.TIM_Period        = 100u - 1u; /* 100 us = 10 kSPS */
    tim.TIM_ClockDivision = TIM_CKD_DIV1;
    TIM_TimeBaseInit(TIM3, &tim);
    TIM_SelectOutputTrigger(TIM3, TIM_TRGOSource_Update);
    TIM_Cmd(TIM3, ENABLE);
}

static inline uint16_t adc_apply_cal(uint16_t raw)
{
    int32_t v = (int32_t)raw + (int32_t)s_adc_cal_val;
    if (raw == 0u || v < 0) return 0u;
    if (raw >= 4095u || v > 4095) return 4095u;
    return (uint16_t)v;
}

static inline int32_t convert_current(uint8_t channel, float code, float bias, float mv_per_lsb)
{
    float mv = (code - bias) * mv_per_lsb;
    if (channel == RANGE_UA) return current_round((mv - s_cal.zero_low_mv) * 2.0f * s_cal.gain_low);
    if (channel == RANGE_MA) return current_round((mv - s_cal.zero_mid_mv) * 200.0f * s_cal.gain_mid);
    return current_round((mv - s_cal.zero_high_mv) * 10000.0f * s_cal.gain_high);
}

static inline int32_t decode_frame_i_100na(uint8_t block_rng, uint16_t r_low, uint16_t r_mid,
                                           uint16_t r_high, float vbias_adc, float mv_per_lsb,
                                           uint8_t *used_rng)
{
    /* A clipped fine channel can still be read on the next series shunt. */
    if (block_rng == RANGE_UA && r_low < 3850u) {
        *used_rng = RANGE_UA;
        return convert_current(*used_rng, r_low, vbias_adc, mv_per_lsb);
    }
    if (block_rng <= RANGE_MA && r_mid < 3850u) {
        *used_rng = RANGE_MA;
        return convert_current(*used_rng, r_mid, vbias_adc, mv_per_lsb);
    }
    *used_rng = RANGE_A;
    return convert_current(*used_rng, r_high, vbias_adc, mv_per_lsb);
}

static void process_adc_half(const volatile uint16_t frames[ADC_HALF_FRAMES][ADC_CH_COUNT])
{
    /* Compute average VREF & VBIAS for this 1 ms block to reduce reference noise */
    uint32_t sum_ch[6] = {0};
    for (uint8_t i = 0; i < ADC_HALF_FRAMES; i++) {
        for (uint8_t c = 0; c < 6; c++) {
            sum_ch[c] += adc_apply_cal(frames[i][c]);
        }
    }

    float avg_vref  = (float)sum_ch[4] * (1.0f / (float)ADC_HALF_FRAMES);
    float avg_vbias = (float)sum_ch[5] * (1.0f / (float)ADC_HALF_FRAMES);
    if (avg_vref > 1500.0f) {
        float new_vdda = (3.000f * 4095.0f) / avg_vref;
        s_vdda_v = s_vdda_v * 0.9f + new_vdda * 0.1f;
    }
    if (s_vbias_adc < 1.0f) {
        s_vbias_adc = avg_vbias;
    } else {
        s_vbias_adc = s_vbias_adc * 0.9f + avg_vbias * 0.1f;
    }
    float vbias_adc  = s_vbias_adc;
    float mv_per_lsb = (s_vdda_v * 1000.0f) / 4095.0f;
    s_vdda_mv = (uint16_t)(s_vdda_v * 1000.0f + 0.5f);

    for (uint8_t c = 0; c < 6; c++) {
        s_last_raw_mv[c] = ((float)sum_ch[c] * (1.0f / (float)ADC_HALF_FRAMES)) * mv_per_lsb;
    }

    float vbus_mv_f = s_last_raw_mv[3] * 2.0f * s_cal.gain_vbus;
    if (vbus_mv_f < 0.0f) vbus_mv_f = 0.0f;
    uint16_t vbus_mv = (uint16_t)(vbus_mv_f + 0.5f);
    s_vbus_mv = vbus_mv;

    uint32_t ocp_thresh_100na = (uint32_t)s_ocp_limit_ma * 10000u;
    uint32_t ocp_delay_ticks  = (uint32_t)s_ocp_delay_ms * 10u; /* 100 us ticks */
    if (ocp_delay_ticks < 2u) ocp_delay_ticks = 2u;

    /* All 10 frames in this DMA half-buffer were captured under block_rng */
    uint8_t block_rng = s_range_mode;
    uint8_t next_rng  = block_rng;
    uint8_t upranged  = 0u;

    /* If hardware switched range at the end of the previous block, blank the first blank_n frames
     * (covering PMOS switch + INA186A2 + 330R/100nF settling) using the settled frame inside this block. */
    uint8_t blank_n = s_range_blanking;
    uint8_t blank_down = s_blank_downrange;
    int32_t prev_hold  = s_hold_i_100na;
    int32_t settled_i  = prev_hold;
    if (blank_n > 0u) {
        if (blank_n >= ADC_HALF_FRAMES) {
            s_range_blanking = (uint8_t)(blank_n - ADC_HALF_FRAMES);
            blank_n = ADC_HALF_FRAMES;
        } else {
            s_range_blanking = 0u;
            uint8_t dummy_rng;
            settled_i = decode_frame_i_100na(
                block_rng,
                adc_apply_cal(frames[blank_n][0]),
                adc_apply_cal(frames[blank_n][1]),
                adc_apply_cal(frames[blank_n][2]),
                vbias_adc, mv_per_lsb, &dummy_rng
            );
        }
    }

    for (uint8_t i = 0; i < ADC_HALF_FRAMES; i++) {
        uint16_t r_low  = adc_apply_cal(frames[i][0]);
        uint16_t r_mid  = adc_apply_cal(frames[i][1]);
        uint16_t r_high = adc_apply_cal(frames[i][2]);

        uint8_t used_rng = block_rng;
        int32_t i_100na;

        if (i < blank_n) {
            if (blank_down) {
                /* Downranging to higher resolution: replace switching transient with settled fine reading */
                i_100na = settled_i;
            } else {
                /* Upranging: smoothly bridge pre-switch to post-switch settled reading */
                i_100na = prev_hold + (int32_t)(((int64_t)(settled_i - prev_hold) * (int64_t)(i + 1u))
                                                / (int64_t)(blank_n + 1u));
            }
        } else {
            i_100na = decode_frame_i_100na(block_rng, r_low, r_mid, r_high, vbias_adc, mv_per_lsb, &used_rng);
            s_hold_i_100na = i_100na;

            /* Auto-ranging decision (applied ONCE at end of block so this block's past samples stay consistent) */
            if (s_range_lock == RANGE_AUTO && !upranged) {
                if (block_rng == RANGE_UA) {
                    if (r_high > (uint16_t)(vbias_adc + 55.0f)) {
                        next_rng = RANGE_A;
                        upranged = 1u;
                        s_downrange_cnt = 0u;
                    } else if (r_low > 3650u || i_100na > 5000) { /* > 500 uA */
                        next_rng = RANGE_MA;
                        upranged = 1u;
                        s_downrange_cnt = 0u;
                    }
                } else if (block_rng == RANGE_MA) {
                    if (r_mid > 3650u || i_100na > 500000) { /* > 50 mA */
                        next_rng = RANGE_A;
                        upranged = 1u;
                        s_downrange_cnt = 0u;
                    } else if (i_100na < 3000) { /* < 300 uA */
                        if (++s_downrange_cnt >= 50u) { /* 5 ms debounce */
                            next_rng = RANGE_UA;
                            s_downrange_cnt = 0u;
                        }
                    } else {
                        s_downrange_cnt = 0u;
                    }
                } else { /* RANGE_A */
                    if (i_100na < 250000) { /* < 25 mA */
                        if (++s_downrange_cnt >= 30u) { /* 3 ms debounce */
                            next_rng = RANGE_MA;
                            s_downrange_cnt = 0u;
                        }
                    } else {
                        s_downrange_cnt = 0u;
                    }
                }
            }
        }

        s_latest_i_100na = i_100na;

        /* Fast DMA OCP cutoff */
        if (s_ocp_enabled && s_vout_mode != VOUT_OFF) {
            if (i_100na > (int32_t)ocp_thresh_100na) {
                if (++s_ocp_over_cnt >= ocp_delay_ticks) {
                    GPIOB->BCR    = GPIO_Pin_12 | GPIO_Pin_13 | GPIO_Pin_14;
                    s_vout_mode   = VOUT_OFF;
                    s_ocp_tripped = 1u;
                    s_ocp_over_cnt = 0u;
                    push_sys_event("[OCP] Over-current cutoff tripped!");
                }
            } else {
                s_ocp_over_cnt = 0u;
            }
        } else {
            s_ocp_over_cnt = 0u;
        }

        /* 10-minute Blackbox 1-second aggregator */
        if (i_100na < s_bb_sec_min) s_bb_sec_min = i_100na;
        if (i_100na > s_bb_sec_max) s_bb_sec_max = i_100na;
        s_bb_sec_sum  += i_100na;
        s_bb_vbus_sum += vbus_mv;
        if (++s_bb_sec_n >= 10000u) {
            ampcat_bb_entry_t *e = &s_bb_ring[s_bb_head];
            e->min_enc = encode_current_100na(s_bb_sec_min);
            e->avg_enc = encode_current_100na(mean_100na(s_bb_sec_sum, 10000));
            e->max_enc = encode_current_100na(s_bb_sec_max);
            e->vbus_mv = (uint16_t)(s_bb_vbus_sum / 10000u);

            s_bb_head = (uint16_t)((s_bb_head + 1u) % BLACKBOX_SECONDS);
            if (s_bb_count < BLACKBOX_SECONDS) {
                s_bb_count++;
            }
            s_bb_sec_min  = 0x7FFFFFFF;
            s_bb_sec_max  = 0;
            s_bb_sec_sum  = 0;
            s_bb_vbus_sum = 0u;
            s_bb_sec_n    = 0u;
        }

        /* Real-time USB Stream push */
        if (s_stream_mode == STREAM_10KSPS) {
            stream_push_point(i_100na, used_rng, vbus_mv, 10000u, i < blank_n);
        } else if (s_stream_mode == STREAM_1KSPS) {
            s_decim_settling |= (i < blank_n);
            s_decim_isum += i_100na;
            if (used_rng > s_decim_rmax) s_decim_rmax = used_rng;
            if (++s_decim_cnt >= 10u) {
                stream_push_point(mean_100na(s_decim_isum, 10), s_decim_rmax, vbus_mv, 1000u, s_decim_settling);
                s_decim_settling = 0u;
                s_decim_isum = 0;
                s_decim_cnt  = 0u;
                s_decim_rmax = 0u;
            }
        }
    }

    if (s_snapshot_pending) {
        s_snapshot.time_ms = millis();
        s_snapshot.ranks = ADC_CH_COUNT;
        s_snapshot.frames = ADC_HALF_FRAMES;
        s_snapshot.range = block_rng;
        s_snapshot.blank = blank_n;
        s_snapshot.bias_code = vbias_adc;
        s_snapshot.mv_per_code = mv_per_lsb;
        s_snapshot.zero_mid_mv = s_cal.zero_mid_mv;
        s_snapshot.gain_mid = s_cal.gain_mid;
        for (unsigned i = 0; i < ADC_HALF_FRAMES; ++i) {
            for (unsigned rank = 0; rank < ADC_CH_COUNT; ++rank)
                s_snapshot.codes[i][rank] = adc_apply_cal(frames[i][rank]);
        }
        s_snapshot_pending = 0;
    }

    /* Apply hardware range switch AFTER decoding this block, blanking start of the NEXT block */
    if (next_rng != block_rng) {
        apply_range_hw(next_rng);
        s_range_blanking  = 6u; /* 600 us covers PMOS switch + INA186A2 + 330R/100nF settling */
        s_blank_downrange = (next_rng < block_rng) ? 1u : 0u;
        s_downrange_cnt   = 0u;
    }
}

void DMA1_Channel1_IRQHandler(void) __attribute__((interrupt("machine")));
void DMA1_Channel1_IRQHandler(void)
{
    if (DMA_GetITStatus(DMA1_IT_HT1) != RESET) {
        DMA_ClearITPendingBit(DMA1_IT_HT1);
        process_adc_half(s_adc_dma_buf[0]);
    }
    if (DMA_GetITStatus(DMA1_IT_TC1) != RESET) {
        DMA_ClearITPendingBit(DMA1_IT_TC1);
        process_adc_half(s_adc_dma_buf[1]);
    }
}

/* ---------------- Calibration Flash Storage (0x0801F000) ---------------- */
static void cal_set_defaults(void)
{
    memset(&s_cal, 0, sizeof(s_cal));
    s_cal.magic     = CAL_MAGIC;
    s_cal.version   = 1u;
    s_cal.gain_low  = 1.0f;
    s_cal.gain_mid  = 1.0f;
    s_cal.gain_high = 1.0f;
    s_cal.gain_vbus = 1.0f;
    s_cal_valid     = 0u;
}

static void cal_load(void)
{
    const ampcat_cal_t *stored = (const ampcat_cal_t *)AMPCAT_CAL_FLASH_ADDR;
    if (stored->magic == CAL_MAGIC) {
        uint32_t calc = crc32_calc((const uint8_t *)stored, sizeof(ampcat_cal_t) - 4u);
        if (calc == stored->crc32) {
            s_cal = *stored;
            s_cal_valid = 1u;
            return;
        }
    }
    cal_set_defaults();
}

static uint8_t cal_save(void)
{
    s_cal.magic   = CAL_MAGIC;
    s_cal.version = 1u;
    s_cal.crc32   = crc32_calc((const uint8_t *)&s_cal, sizeof(ampcat_cal_t) - 4u);

    __attribute__((aligned(4))) uint8_t page[AMPCAT_FLASH_PAGE_SIZE];
    memset(page, 0xFF, sizeof(page));
    memcpy(page, &s_cal, sizeof(s_cal));

    __disable_irq();
    FLASH_Status st1 = FLASH_ROM_ERASE(AMPCAT_CAL_FLASH_ADDR, AMPCAT_FLASH_PAGE_SIZE);
    FLASH_Status st2 = (st1 == FLASH_COMPLETE)
                       ? FLASH_ROM_WRITE(AMPCAT_CAL_FLASH_ADDR, (uint32_t *)page, AMPCAT_FLASH_PAGE_SIZE)
                       : st1;
    __enable_irq();

    if (st1 != FLASH_COMPLETE || st2 != FLASH_COMPLETE) {
        return STATUS_ERR_FLASH;
    }
    s_cal_valid = 1u;
    return STATUS_OK;
}

/* ---------------- Cold-Socket 4-State Debounced Machine ---------------- */
static uint8_t  s_raw_attach_prev = ATTACH_OPEN;
static uint32_t s_raw_attach_since = 0u;

static uint8_t read_raw_attach(void)
{
    uint8_t cc_att = (GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_8) == Bit_RESET) ? 1u : 0u;
    uint8_t sbu_hi = (GPIO_ReadInputDataBit(GPIOC, GPIO_Pin_12) != Bit_RESET) ? 1u : 0u;
    if (!cc_att && sbu_hi)  return ATTACH_OPEN;
    if (cc_att && sbu_hi)   return ATTACH_USBC;
    if (!cc_att && !sbu_hi) return ATTACH_CATTAIL;
    return ATTACH_FAULT;
}

static void poll_cold_socket(void)
{
    uint8_t raw = read_raw_attach();
    uint32_t now = millis();
    if (raw != s_raw_attach_prev) {
        s_raw_attach_prev  = raw;
        s_raw_attach_since = now;
        return;
    }
    if (raw == s_attach_state) {
        return;
    }

    uint32_t need_ms = (raw == ATTACH_USBC) ? 120u : (raw == ATTACH_OPEN ? 50u : 20u);
    if ((now - s_raw_attach_since) < need_ms) {
        return;
    }

    s_attach_state = raw;
    if (raw == ATTACH_OPEN) {
        apply_mux(MUX_HIZ, 0u);
        apply_power(VOUT_OFF);
        s_ocp_tripped = 0u;
        push_sys_event("[ATTACH] Open -> Cold-Socket 0V");
    } else if (raw == ATTACH_USBC) {
        if (s_auto_policy) {
            apply_mux(MUX_USB20, 0u);
            if (apply_power(VOUT_5V0_SW) == STATUS_OK) {
                push_sys_event("[ATTACH] USB-C -> Auto 5.0V + USB2.0");
            }
        } else {
            push_sys_event("[ATTACH] USB-C detected (manual power)");
        }
    } else if (raw == ATTACH_CATTAIL) {
        apply_power(VOUT_OFF);
        /* Preset UART4 mux direction, keep Hi-Z until user picks voltage/mux */
        GPIO_SetBits(GPIOD, GPIO_Pin_2);
        GPIO_SetBits(GPIOC, GPIO_Pin_8);
        s_mux_mode = MUX_HIZ;
        push_sys_event("[ATTACH] Cat-Tail Probe -> 0V Safe Standby");
    } else {
        apply_mux(MUX_HIZ, 0u);
        apply_power(VOUT_OFF);
        push_sys_event("[FAULT] Invalid CC+SBU -> Locked OFF");
    }
}

/* ---------------- Little-Endian Serialization ---------------- */
static uint16_t rd_u16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* ---------------- EP1 Control Command Dispatcher ---------------- */
static void handle_ctrl_cmd(const uint8_t *req, uint16_t req_len)
{
    static uint8_t rsp[512];
    memset(rsp, 0, 64);

    if (req_len < 4u || req[0] != CTRL_REQ_M0 || req[1] != CTRL_REQ_M1) {
        rsp[0] = CTRL_RSP_M0; rsp[1] = CTRL_RSP_M1;
        rsp[2] = 0u; rsp[3] = 0u; rsp[4] = STATUS_ERR_BAD_CMD;
        usbhs_app_send_ep1(rsp, 5u);
        return;
    }

    uint8_t cmd = req[2];
    uint8_t seq = req[3];
    uint16_t rsp_len = 5u;

    rsp[0] = CTRL_RSP_M0;
    rsp[1] = CTRL_RSP_M1;
    rsp[2] = cmd;
    rsp[3] = seq;
    rsp[4] = STATUS_OK;

    switch (cmd) {
    case CMD_GET_INFO: {
        uint32_t chip_id = DBGMCU_GetCHIPID();
        const volatile uint32_t *uid = (const volatile uint32_t *)0x1FFFF7E8u;
        wr_u16(&rsp[5],  AMPCAT_FW_VERSION);
        wr_u16(&rsp[7],  AMPCAT_HW_VERSION);
        wr_u32(&rsp[9],  chip_id);
        wr_u32(&rsp[13], uid[0]);
        wr_u32(&rsp[17], uid[1]);
        wr_u32(&rsp[21], uid[2]);
        wr_u16(&rsp[25], s_vdda_mv);
        wr_u16(&rsp[27], s_vbus_mv);
        wr_u32(&rsp[29], (uint32_t)s_latest_i_100na);
        rsp[33] = s_vout_mode;
        rsp[34] = s_auto_policy;
        rsp[35] = s_range_mode;
        rsp[36] = s_range_lock;
        rsp[37] = s_mux_mode;
        rsp[38] = s_attach_state;
        rsp[39] = s_ocp_enabled;
        rsp[40] = s_ocp_tripped;
        wr_u16(&rsp[41], s_ocp_limit_ma);
        wr_u16(&rsp[43], s_ocp_delay_ms);
        rsp[45] = s_stream_mode;
        rsp[46] = s_led_bright;
        wr_u32(&rsp[47], s_uart_baud);
        rsp[51] = s_cal_valid;
        rsp[52] = g_usb_is_hs;
        wr_u16(&rsp[53], s_bb_count);
        wr_u32(&rsp[55], millis());
        rsp_len = 59u;
        break;
    }

    case CMD_GET_ADC_BLOCK: {
        if (!g_usb_is_hs) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        uint32_t start = millis();
        s_snapshot_pending = 1;
        while (s_snapshot_pending && millis() - start < 5u) {}
        if (s_snapshot_pending) {
            s_snapshot_pending = 0;
            rsp[4] = STATUS_ERR_FAULT;
            break;
        }
        const volatile uint8_t *bytes = (const volatile uint8_t *)&s_snapshot;
        for (unsigned i = 0; i < sizeof(s_snapshot); ++i) rsp[5 + i] = bytes[i];
        rsp_len = 5u + sizeof(s_snapshot);
        break;
    }

    case CMD_GET_BLACKBOX: {
        uint16_t start_idx = (req_len >= 6u) ? rd_u16(&req[4]) : 0u;
        uint16_t want      = (req_len >= 8u) ? rd_u16(&req[6]) : 50u;
        uint16_t total     = s_bb_count;
        uint16_t max_entries = (uint16_t)((usbhs_app_max_pkt() - 9u) / sizeof(ampcat_bb_entry_t));
        if (want > max_entries) want = max_entries;

        uint16_t avail = (start_idx < total) ? (uint16_t)(total - start_idx) : 0u;
        uint16_t send  = (want < avail) ? want : avail;

        wr_u16(&rsp[5], total);
        wr_u16(&rsp[7], send);

        /* Chronological order: oldest entry is at (head - count) mod 600 */
        uint16_t oldest = (uint16_t)((s_bb_head + BLACKBOX_SECONDS - total) % BLACKBOX_SECONDS);
        for (uint16_t i = 0; i < send; i++) {
            uint16_t slot = (uint16_t)((oldest + start_idx + i) % BLACKBOX_SECONDS);
            memcpy(&rsp[9 + i * sizeof(ampcat_bb_entry_t)], &s_bb_ring[slot], sizeof(ampcat_bb_entry_t));
        }
        rsp_len = (uint16_t)(9u + send * sizeof(ampcat_bb_entry_t));
        break;
    }

    case CMD_CLEAR_BLACKBOX:
        __disable_irq();
        s_bb_head = 0u;
        s_bb_count = 0u;
        s_bb_sec_n = 0u;
        s_bb_sec_min = 0x7FFFFFFF;
        s_bb_sec_max = 0;
        s_bb_sec_sum = 0;
        s_bb_vbus_sum = 0u;
        __enable_irq();
        break;

    case CMD_SET_STREAM:
        if (req_len < 5u || req[4] > STREAM_10KSPS) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        stream_reset(req[4]);
        break;

    case CMD_CALIBRATE_ZERO: {
        /* Average 32 ms of current DMA channel readings relative to VBIAS */
        float sum_l = 0.0f, sum_m = 0.0f, sum_h = 0.0f;
        for (int k = 0; k < 32; k++) {
            delay_ms(2);
            float vb = s_last_raw_mv[5];
            sum_l += (s_last_raw_mv[0] - vb);
            sum_m += (s_last_raw_mv[1] - vb);
            sum_h += (s_last_raw_mv[2] - vb);
        }
        s_cal.zero_low_mv  = sum_l / 32.0f;
        s_cal.zero_mid_mv  = sum_m / 32.0f;
        s_cal.zero_high_mv = sum_h / 32.0f;
        rsp[4] = cal_save();
        memcpy(&rsp[5],  &s_cal.zero_low_mv, 4);
        memcpy(&rsp[9],  &s_cal.zero_mid_mv, 4);
        memcpy(&rsp[13], &s_cal.zero_high_mv, 4);
        rsp_len = 17u;
        push_sys_event("[CAL] Zero offsets saved to Flash");
        break;
    }

    case CMD_CALIBRATE_GAIN: {
        if (req_len < 9u || req[4] > 3u) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        float scale;
        memcpy(&scale, &req[5], 4);
        if (scale < 0.5f || scale > 1.5f) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        if (req[4] == 0u) s_cal.gain_low  = scale;
        if (req[4] == 1u) s_cal.gain_mid  = scale;
        if (req[4] == 2u) s_cal.gain_high = scale;
        if (req[4] == 3u) s_cal.gain_vbus = scale;
        rsp[4] = cal_save();
        break;
    }

    case CMD_RESET_CAL:
        cal_set_defaults();
        rsp[4] = cal_save();
        break;

    case CMD_SET_LED:
        if (req_len < 5u) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        s_led_bright = (req[4] <= 100u) ? req[4] : 100u;
        if (req_len >= 9u) {
            s_led_override = req[5];
            s_led_man_r    = req[6];
            s_led_man_g    = req[7];
            s_led_man_b    = req[8];
        }
        break;

    case CMD_SET_VOUT_MODE: {
        if (req_len < 5u) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        if (req_len >= 6u && req[5] != 0xFFu) {
            s_auto_policy = (req[5] != 0u) ? 1u : 0u;
        }
        rsp[4] = apply_power(req[4]);
        rsp[5] = s_vout_mode;
        rsp_len = 6u;
        break;
    }

    case CMD_PULSE_COLD_REBOOT: {
        uint16_t off_ms = (req_len >= 6u) ? rd_u16(&req[4]) : 200u;
        uint8_t  hiz    = (req_len >= 7u) ? req[6] : 1u;
        if (off_ms < 50u) off_ms = 50u;
        if (off_ms > 10000u) off_ms = 10000u;

        uint8_t prev_vout = s_vout_mode;
        uint8_t prev_mux  = s_mux_mode;
        if (prev_vout == VOUT_OFF) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        push_sys_event("[REBOOT] Cold reboot started");
        if (hiz) {
            GPIO_SetBits(GPIOD, GPIO_Pin_2); /* D+/D- Hi-Z prevents back-powering DUT! */
        }
        apply_power(VOUT_OFF);
        delay_ms(off_ms);
        rsp[4] = apply_power(prev_vout);
        if (hiz && prev_mux != MUX_HIZ) {
            apply_mux(prev_mux, s_uart_baud);
        }
        push_sys_event("[REBOOT] Power restored");
        break;
    }

    case CMD_SET_OCP_CONFIG:
        if (req_len < 9u) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        s_ocp_enabled  = (req[4] != 0u) ? 1u : 0u;
        s_ocp_limit_ma = rd_u16(&req[5]);
        s_ocp_delay_ms = rd_u16(&req[7]);
        s_ocp_tripped  = 0u;
        s_ocp_over_cnt = 0u;
        break;

    case CMD_SET_DATA_MUX: {
        if (req_len < 5u || req[4] > MUX_UART4) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        uint32_t baud = (req_len >= 9u) ? rd_u32(&req[5]) : 0u;
        apply_mux(req[4], baud);
        rsp[5] = s_mux_mode;
        rsp_len = 6u;
        break;
    }

    case CMD_UART_TX_DATA: {
        if (!s_uart_enabled || req_len <= 4u) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        for (uint16_t i = 4u; i < req_len; i++) {
            while (USART_GetFlagStatus(UART4, USART_FLAG_TXE) == RESET) {
            }
            USART_SendData(UART4, req[i]);
        }
        break;
    }

    case CMD_SET_RANGE_MODE:
        if (req_len < 5u || (req[4] > RANGE_A && req[4] != RANGE_AUTO)) {
            rsp[4] = STATUS_ERR_PARAM;
            break;
        }
        s_range_lock = req[4];
        if (s_range_lock != RANGE_AUTO) {
            apply_range_hw(s_range_lock);
        }
        rsp[5] = s_range_mode;
        rsp_len = 6u;
        break;

    case CMD_ENTER_BOOTLOADER:
        s_pending_bl = 1u;
        break;

    default:
        rsp[4] = STATUS_ERR_BAD_CMD;
        break;
    }

    usbhs_app_send_ep1(rsp, rsp_len);
}

/* ---------------- Tasteful Zero-Light-Pollution Status LED ---------------- */
static void update_status_led(uint32_t now)
{
    static uint32_t last_ms = 0u;
    if ((now - last_ms) < 50u) {
        return;
    }
    last_ms = now;

    uint8_t r = 0u, g = 0u, b = 0u;
    if (s_led_override) {
        r = s_led_man_r; g = s_led_man_g; b = s_led_man_b;
    } else {
        uint8_t max_br = (uint8_t)((s_led_bright * 12u) / 100u); /* 0% -> off, 100% -> 12/255 max */
        if (s_led_bright > 0u && max_br == 0u) max_br = 1u;
        uint8_t alert_br = (max_br > 3u) ? max_br : 3u;

        if (s_ocp_tripped || s_attach_state == ATTACH_FAULT) {
            /* Critical safety alert: gentle dim red blink */
            r = ((now / 200u) & 1u) ? (uint8_t)(alert_br + 1u) : 0u;
        } else if (s_attach_state == ATTACH_CATTAIL && s_vout_mode == VOUT_OFF) {
            /* Cat-Tail waiting voltage pick: gentle amber double-blink */
            uint32_t p = (now / 150u) % 10u;
            if (p == 0u || p == 2u) {
                r = alert_br;
                g = (uint8_t)(alert_br - 1u);
            }
        } else if (max_br > 0u) {
            /* Only illuminate during normal operation if user explicitly enabled brightness > 0% */
            if (s_vout_mode == VOUT_OFF) {
                b = max_br;
            } else {
                int32_t i = s_latest_i_100na;
                if (i < 10000) {
                    g = max_br;
                    b = max_br;
                } else if (i < 5000000) {
                    g = max_br;
                } else {
                    r = (uint8_t)(max_br + 1u);
                    g = (uint8_t)(max_br / 2u);
                }
            }
        }
    }
    /* A latched WS2812 needs no periodic refresh. Avoid SPI traffic at
     * 20 Hz when dark or steady; the first status still replaces boot blue. */
    static uint32_t last_rgb = UINT32_MAX;
    uint32_t rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    if (rgb != last_rgb) {
        ws2812_set_rgb(r, g, b);
        last_rgb = rgb;
    }
}

/* ---------------- Flush UART4 RX Ring -> Event Queue ---------------- */
static void poll_uart_rx(void)
{
    if (s_uart_rx_head == s_uart_rx_tail) {
        return;
    }
    uint8_t tmp[EVT_MAX_PAYLOAD];
    uint8_t n = 0u;
    while (s_uart_rx_tail != s_uart_rx_head && n < EVT_MAX_PAYLOAD) {
        uint8_t ch = s_uart_rx_ring[s_uart_rx_tail];
        s_uart_rx_tail = (uint16_t)((s_uart_rx_tail + 1u) % UART_RX_RING_SZ);
        tmp[n++] = ch;
        if (ch == '\n') {
            break;
        }
    }
    if (n > 0u) {
        push_event(EVENT_UART_RX, tmp, n);
    }
}

/* ---------------- Board GPIO Init ---------------- */
static void board_gpio_init(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                           RCC_APB2Periph_GPIOC | RCC_APB2Periph_GPIOD, ENABLE);

    GPIO_ResetBits(GPIOB, GPIO_Pin_10 | GPIO_Pin_11 | GPIO_Pin_12 |
                          GPIO_Pin_13 | GPIO_Pin_14);
    GPIO_ResetBits(GPIOC, GPIO_Pin_8);
    GPIO_SetBits(GPIOD, GPIO_Pin_2); /* USB_OE_N = 1 -> Hi-Z */

    GPIO_InitTypeDef gpio = {0};
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode  = GPIO_Mode_Out_PP;
    gpio.GPIO_Pin   = GPIO_Pin_10 | GPIO_Pin_11 | GPIO_Pin_12 |
                      GPIO_Pin_13 | GPIO_Pin_14;
    GPIO_Init(GPIOB, &gpio);

    gpio.GPIO_Pin = GPIO_Pin_8;
    GPIO_Init(GPIOC, &gpio);

    gpio.GPIO_Pin = GPIO_Pin_2;
    GPIO_Init(GPIOD, &gpio);

    /* Sense pins: PA8 (CC_ATTACH_N, bonded with PC9 kept AIN), PC12 (SBU_DET_N) */
    gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    gpio.GPIO_Pin  = GPIO_Pin_8;
    GPIO_Init(GPIOA, &gpio);
    gpio.GPIO_Pin  = GPIO_Pin_12;
    GPIO_Init(GPIOC, &gpio);
}

void HardFault_Handler(void) __attribute__((interrupt("machine")));
void HardFault_Handler(void)
{
    GPIOB->BCR = GPIO_Pin_12 | GPIO_Pin_13 | GPIO_Pin_14;
    NVIC_SystemReset();
    while (1) {
    }
}

int main(void)
{
    /* Confirm healthy App boot to Bootloader */
    AMPCAT_BOOT_MAILBOX->fail_magic = AMPCAT_MAILBOX_FAIL_MAGIC;
    AMPCAT_BOOT_MAILBOX->boot_fails = 0u;

    board_gpio_init();
    systick_init();
    cal_load();
    ws2812_spi2_init();
    ws2812_set_rgb(0, 0, 3);

    adc_dma_tim3_init();
    usbhs_app_init(g_clock_from_hse);

    /* Initialize attach state cleanly */
    s_raw_attach_prev  = ATTACH_OPEN;
    s_raw_attach_since = millis();

    while (1) {
        /* 1. Handle EP1 Control Commands */
        if (g_ep1_rx_ready) {
            handle_ctrl_cmd(g_ep1_rx_buf, g_ep1_rx_len);
            uint32_t t0 = millis();
            while (usbhs_app_ep1_tx_busy() && (millis() - t0) < 500u) {
            }
            usbhs_app_rearm_ep1_rx();

            if (s_pending_bl) {
                apply_mux(MUX_HIZ, 0u);
                apply_power(VOUT_OFF);
                ws2812_set_rgb(0, 0, 0);
                delay_ms(30);
                usbhs_app_deinit();
                delay_ms(20);
                AMPCAT_BOOT_MAILBOX->stay_magic = AMPCAT_MAILBOX_STAY_MAGIC;
                NVIC_SystemReset();
            }
        }

        /* 2. Pump EP2 High-Speed Stream Packets (0xAC01) & Events (0xAC04) */
        if (g_usb_configured && !usbhs_app_ep2_tx_busy()) {
            uint8_t sent = 0u;
            /* Always drain in acquisition order, even with both slots full. */
            uint8_t idx = s_stream_queue.read_idx;
            if (s_stream_queue.ready[idx] && usbhs_app_send_ep2(s_stream_buf[idx], s_stream_ready_len[idx])) {
                stream_release(&s_stream_queue);
                sent = 1u;
            }
            if (!sent && s_evt_tail != s_evt_head) {
                static uint8_t evt_pkt[sizeof(ampcat_event_hdr_t) + EVT_MAX_PAYLOAD];
                evt_slot_t *slot = &s_evt_q[s_evt_tail];
                ampcat_event_hdr_t *eh = (ampcat_event_hdr_t *)evt_pkt;
                eh->magic        = PKT_MAGIC_EVENT;
                eh->seq          = s_evt_seq++;
                eh->timestamp_ms = slot->ts_ms;
                eh->event_type   = slot->type;
                eh->data_len     = slot->len;
                memcpy(evt_pkt + sizeof(ampcat_event_hdr_t), slot->data, slot->len);
                if (usbhs_app_send_ep2(evt_pkt, (uint16_t)(sizeof(ampcat_event_hdr_t) + slot->len))) {
                    s_evt_tail = (uint8_t)((s_evt_tail + 1u) % EVT_Q_SLOTS);
                }
            }
        }

        /* 3. Cold-Socket State Machine, UART4 RX, and Gentle Status LED */
        poll_cold_socket();
        poll_uart_rx();
        update_status_led(millis());
    }
}
