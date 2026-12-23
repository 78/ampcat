#include "boot_shared.h"
#include "usbhs_bl.h"
#include "ch32v30x.h"
#include <string.h>

extern uint8_t g_clock_from_hse;

/* ---------------- Free-running 64-bit SysTick @ HCLK/8 = 12 MHz ---------------- */
#define SYSTICK_TICKS_PER_US  12u
#define SYSTICK_TICKS_PER_MS  12000u

static void systick_init(void)
{
    SysTick->CTLR = 0u;
    SysTick->SR   = 0u;
    SysTick->CNT  = 0u;
    SysTick->CMP  = 0xFFFFFFFFFFFFFFFFULL;
    SysTick->CTLR = (1u << 0); /* STE=1, STCLK=0 (HCLK/8=12MHz), up-counting */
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
    return (uint32_t)(systick_cnt() / SYSTICK_TICKS_PER_MS);
}

static void delay_ms(uint32_t ms)
{
    uint64_t target = systick_cnt() + (uint64_t)ms * SYSTICK_TICKS_PER_MS;
    while (systick_cnt() < target) {
    }
}

/* ---------------- Safe Cold-Socket GPIO & WS2812B-2020 Status LED ---------------- */
static void board_safe_gpio_init(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                           RCC_APB2Periph_GPIOC | RCC_APB2Periph_GPIOD, ENABLE);

    /* Ensure all power switches OFF and data mux Hi-Z BEFORE enabling outputs */
    GPIO_ResetBits(GPIOB, GPIO_Pin_10 | GPIO_Pin_11 | GPIO_Pin_12 |
                          GPIO_Pin_13 | GPIO_Pin_14 | GPIO_Pin_15);
    GPIO_ResetBits(GPIOC, GPIO_Pin_8);
    GPIO_SetBits(GPIOD, GPIO_Pin_2); /* USB_OE_N = 1 -> FSUSB42UMX Hi-Z */

    GPIO_InitTypeDef gpio = {0};
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode  = GPIO_Mode_Out_PP;

    gpio.GPIO_Pin = GPIO_Pin_10 | GPIO_Pin_11 | GPIO_Pin_12 |
                    GPIO_Pin_13 | GPIO_Pin_14 | GPIO_Pin_15;
    GPIO_Init(GPIOB, &gpio);

    gpio.GPIO_Pin = GPIO_Pin_8;
    GPIO_Init(GPIOC, &gpio);

    gpio.GPIO_Pin = GPIO_Pin_2;
    GPIO_Init(GPIOD, &gpio);
}

static inline void delay_cycles(uint32_t n)
{
    while (n--) {
        __asm volatile ("nop");
    }
}

/* Bit-bang 1x WS2812B-2020-V6 on PB15 (GRB order) at 96 MHz.
 * Disables interrupts for only ~30 us while shifting 24 bits.
 */
static void ws2812_set_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    uint32_t grb = ((uint32_t)g << 16) | ((uint32_t)r << 8) | (uint32_t)b;

    __disable_irq();
    for (int i = 23; i >= 0; i--) {
        GPIOB->BSHR = GPIO_Pin_15;
        if (grb & (1u << i)) {
            /* T1H ~ 0.75 us, T1L ~ 0.50 us */
            delay_cycles(16);
            GPIOB->BCR = GPIO_Pin_15;
            delay_cycles(10);
        } else {
            /* T0H ~ 0.35 us, T0L ~ 0.85 us */
            delay_cycles(7);
            GPIOB->BCR = GPIO_Pin_15;
            delay_cycles(19);
        }
    }
    __enable_irq();
}

/* ---------------- Standard IEEE CRC32 ---------------- */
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

/* ---------------- App Verification & Jump ---------------- */
static uint8_t app_is_valid(ampcat_app_meta_t *out_meta)
{
    const ampcat_app_meta_t *meta = (const ampcat_app_meta_t *)AMPCAT_APP_META_ADDR;
    if (out_meta) {
        *out_meta = *meta;
    }
    if (meta->magic != AMPCAT_META_MAGIC) {
        return 0u;
    }
    if (meta->app_size == 0u || meta->app_size > AMPCAT_APP_MAX_SIZE) {
        return 0u;
    }
    /* First word at APP_FLASH_ADDR must not be erased 0xFFFFFFFF */
    uint32_t first_word = *(const volatile uint32_t *)AMPCAT_APP_FLASH_ADDR;
    if (first_word == 0xFFFFFFFFu || first_word == 0x00000000u) {
        return 0u;
    }
    uint32_t calc = crc32_calc((const uint8_t *)AMPCAT_APP_FLASH_ADDR, meta->app_size);
    return (calc == meta->app_crc32) ? 1u : 0u;
}

static void jump_to_app(void)
{
    ws2812_set_rgb(0, 0, 0);
    usbhs_bl_deinit();
    delay_ms(20);

    __disable_irq();
    SysTick->CTLR = 0u;

    /* Reset GPIO & RCC clocks cleanly before handing off to App */
    GPIO_DeInit(GPIOA);
    GPIO_DeInit(GPIOB);
    GPIO_DeInit(GPIOC);
    GPIO_DeInit(GPIOD);
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                           RCC_APB2Periph_GPIOC | RCC_APB2Periph_GPIOD, DISABLE);

    /* Clear all pending PFIC interrupts */
    for (int i = 0; i < 8; i++) {
        PFIC->IRER[i] = 0xFFFFFFFFu;
        PFIC->IPRR[i] = 0xFFFFFFFFu;
    }

    __asm volatile ("fence.i");

    /* Bootloader stays in Machine Mode (MPP=11), so direct jump to 0x00004000
     * executes App's _start -> handle_reset with full M-mode privileges.
     */
    void (*app_entry)(void) = (void (*)(void))AMPCAT_APP_EXEC_ADDR;
    app_entry();

    while (1) {
    }
}

/* ---------------- Buffered 256-Byte Fast Flash Writer ---------------- */
static uint8_t  s_page_dirty = 0u;
static uint32_t s_page_addr  = 0u;
static __attribute__((aligned(4))) uint8_t s_page_buf[AMPCAT_FLASH_PAGE_SIZE];

static void page_cache_reset(void)
{
    s_page_dirty = 0u;
    s_page_addr  = 0u;
    memset(s_page_buf, 0xFF, sizeof(s_page_buf));
}

static uint8_t page_cache_flush(void)
{
    if (!s_page_dirty) {
        return BL_OK;
    }
    if (s_page_addr < AMPCAT_APP_FLASH_ADDR ||
        (s_page_addr + AMPCAT_FLASH_PAGE_SIZE) > AMPCAT_APP_META_ADDR) {
        return BL_ERR_RANGE;
    }

    __disable_irq();
    FLASH_Status st = FLASH_ROM_WRITE(s_page_addr, (uint32_t *)s_page_buf, AMPCAT_FLASH_PAGE_SIZE);
    __enable_irq();
    if (st != FLASH_COMPLETE) {
        return BL_ERR_FLASH;
    }
    /* Read-back verify every byte */
    if (memcmp((const void *)s_page_addr, s_page_buf, AMPCAT_FLASH_PAGE_SIZE) != 0) {
        return BL_ERR_FLASH;
    }

    s_page_dirty = 0u;
    return BL_OK;
}

static uint8_t write_flash_bytes(uint32_t addr, const uint8_t *data, uint32_t len)
{
    if (len == 0u || addr < AMPCAT_APP_FLASH_ADDR ||
        addr >= AMPCAT_APP_META_ADDR || (addr + len) > AMPCAT_APP_META_ADDR) {
        return BL_ERR_RANGE;
    }

    while (len > 0u) {
        uint32_t page_base = addr & ~(AMPCAT_FLASH_PAGE_SIZE - 1u);
        uint32_t offset    = addr - page_base;
        uint32_t chunk     = AMPCAT_FLASH_PAGE_SIZE - offset;
        if (chunk > len) {
            chunk = len;
        }

        if (s_page_dirty && s_page_addr != page_base) {
            uint8_t st = page_cache_flush();
            if (st != BL_OK) {
                return st;
            }
        }
        if (!s_page_dirty) {
            s_page_addr = page_base;
            memset(s_page_buf, 0xFF, sizeof(s_page_buf));
            s_page_dirty = 1u;
        }

        memcpy(&s_page_buf[offset], data, chunk);
        addr += chunk;
        data += chunk;
        len  -= chunk;

        /* Auto-flush when reaching the end of a 256-byte page */
        if (offset + chunk == AMPCAT_FLASH_PAGE_SIZE) {
            uint8_t st = page_cache_flush();
            if (st != BL_OK) {
                return st;
            }
        }
    }
    return BL_OK;
}

/* ---------------- Little-Endian Helpers ---------------- */
static uint32_t rd_u32(const uint8_t *p)
{
    return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* ---------------- Bootloader Command Handler ---------------- */
static uint8_t s_stay_reason  = 0u;
static uint8_t s_pending_boot = 0u;
static uint8_t s_pending_rst  = 0u;
static uint32_t s_activity_ms = 0u;

static void handle_usb_command(const uint8_t *req, uint16_t req_len)
{
    uint8_t rsp[64];
    memset(rsp, 0, sizeof(rsp));

    if (req_len < 4u || req[0] != BL_REQ_MAGIC0 || req[1] != BL_REQ_MAGIC1) {
        rsp[0] = BL_RSP_MAGIC0;
        rsp[1] = BL_RSP_MAGIC1;
        rsp[2] = 0u;
        rsp[3] = 0u;
        rsp[4] = BL_ERR_BAD_CMD;
        usbhs_bl_send_ep2(rsp, 5u);
        return;
    }

    uint8_t cmd = req[2];
    uint8_t seq = req[3];
    uint16_t rsp_len = 5u;

    /* Any valid host command keeps us in Bootloader mode indefinitely */
    s_stay_reason |= BL_STAY_HOST;
    s_activity_ms = millis();

    rsp[0] = BL_RSP_MAGIC0;
    rsp[1] = BL_RSP_MAGIC1;
    rsp[2] = cmd;
    rsp[3] = seq;
    rsp[4] = BL_OK;

    switch (cmd) {
    case BL_CMD_INFO: {
        ampcat_app_meta_t meta;
        uint8_t valid = app_is_valid(&meta);
        uint32_t chip_id = DBGMCU_GetCHIPID();
        const volatile uint32_t *uid = (const volatile uint32_t *)0x1FFFF7E8u;

        wr_u16(&rsp[5],  AMPCAT_BL_VERSION);
        wr_u32(&rsp[7],  AMPCAT_APP_FLASH_ADDR);
        wr_u32(&rsp[11], AMPCAT_APP_MAX_SIZE);
        wr_u32(&rsp[15], AMPCAT_FLASH_PAGE_SIZE);
        wr_u32(&rsp[19], chip_id);
        wr_u32(&rsp[23], uid[0]);
        wr_u32(&rsp[27], uid[1]);
        wr_u32(&rsp[31], uid[2]);
        rsp[35] = g_clock_from_hse;
        rsp[36] = valid;
        rsp[37] = s_stay_reason;
        wr_u32(&rsp[38], valid ? meta.app_size  : 0u);
        wr_u32(&rsp[42], valid ? meta.app_crc32 : 0u);
        rsp_len = 46u;
        break;
    }

    case BL_CMD_ERASE: {
        if (req_len < 12u) {
            rsp[4] = BL_ERR_BAD_CMD;
            break;
        }
        uint32_t addr = rd_u32(&req[4]);
        uint32_t len  = rd_u32(&req[8]);
        if ((addr & 0xFFu) != 0u || (len & 0xFFu) != 0u || len == 0u) {
            rsp[4] = BL_ERR_ALIGN;
            break;
        }
        if (addr < AMPCAT_APP_FLASH_ADDR || addr >= AMPCAT_APP_META_ADDR ||
            (addr + len) > AMPCAT_APP_META_ADDR) {
            rsp[4] = BL_ERR_RANGE;
            break;
        }
        page_cache_reset();
        /* Invalidate App metadata first so interrupted flash never boots garbage */
        __disable_irq();
        FLASH_Status st1 = FLASH_ROM_ERASE(AMPCAT_APP_META_ADDR, AMPCAT_FLASH_PAGE_SIZE);
        FLASH_Status st2 = (st1 == FLASH_COMPLETE) ? FLASH_ROM_ERASE(addr, len) : st1;
        __enable_irq();
        if (st1 != FLASH_COMPLETE || st2 != FLASH_COMPLETE) {
            rsp[4] = BL_ERR_FLASH;
            break;
        }
        break;
    }

    case BL_CMD_WRITE: {
        if (req_len < 9u) {
            rsp[4] = BL_ERR_BAD_CMD;
            break;
        }
        uint32_t addr = rd_u32(&req[4]);
        uint8_t  len  = req[8];
        if (len == 0u || len > 55u || (uint16_t)(9u + len) > req_len) {
            rsp[4] = BL_ERR_BAD_CMD;
            break;
        }
        rsp[4] = write_flash_bytes(addr, &req[9], len);
        break;
    }

    case BL_CMD_COMMIT: {
        if (req_len < 12u) {
            rsp[4] = BL_ERR_BAD_CMD;
            break;
        }
        uint32_t app_size = rd_u32(&req[4]);
        uint32_t exp_crc  = rd_u32(&req[8]);
        if (app_size == 0u || app_size > AMPCAT_APP_MAX_SIZE) {
            rsp[4] = BL_ERR_RANGE;
            break;
        }
        uint8_t st = page_cache_flush();
        if (st != BL_OK) {
            rsp[4] = st;
            break;
        }
        uint32_t calc_crc = crc32_calc((const uint8_t *)AMPCAT_APP_FLASH_ADDR, app_size);
        wr_u32(&rsp[5], calc_crc);
        rsp_len = 9u;
        if (calc_crc != exp_crc) {
            rsp[4] = BL_ERR_CRC;
            break;
        }

        __attribute__((aligned(4))) uint8_t meta_page[AMPCAT_FLASH_PAGE_SIZE];
        memset(meta_page, 0xFF, sizeof(meta_page));
        ampcat_app_meta_t meta;
        meta.magic        = AMPCAT_META_MAGIC;
        meta.app_size     = app_size;
        meta.app_crc32    = calc_crc;
        meta.meta_version = 1u;
        memcpy(meta_page, &meta, sizeof(meta));

        __disable_irq();
        FLASH_Status st_e = FLASH_ROM_ERASE(AMPCAT_APP_META_ADDR, AMPCAT_FLASH_PAGE_SIZE);
        FLASH_Status st_w = (st_e == FLASH_COMPLETE)
                            ? FLASH_ROM_WRITE(AMPCAT_APP_META_ADDR, (uint32_t *)meta_page, AMPCAT_FLASH_PAGE_SIZE)
                            : st_e;
        __enable_irq();
        if (st_e != FLASH_COMPLETE || st_w != FLASH_COMPLETE ||
            memcmp((const void *)AMPCAT_APP_META_ADDR, meta_page, sizeof(meta)) != 0) {
            rsp[4] = BL_ERR_FLASH;
            break;
        }
        /* Clear boot fail counter on freshly committed image */
        AMPCAT_BOOT_MAILBOX->fail_magic = AMPCAT_MAILBOX_FAIL_MAGIC;
        AMPCAT_BOOT_MAILBOX->boot_fails = 0u;
        break;
    }

    case BL_CMD_BOOT: {
        if (!app_is_valid(NULL)) {
            rsp[4] = BL_ERR_NO_APP;
            break;
        }
        s_pending_boot = 1u;
        break;
    }

    case BL_CMD_READ: {
        if (req_len < 9u) {
            rsp[4] = BL_ERR_BAD_CMD;
            break;
        }
        uint32_t addr = rd_u32(&req[4]);
        uint8_t  len  = req[8];
        if (len == 0u || len > 55u) {
            rsp[4] = BL_ERR_RANGE;
            break;
        }
        /* Allow reading Flash (0x08000000..0x08020000) or Chip UID/Info */
        if (!((addr >= 0x08000000u && (addr + len) <= 0x08020000u) ||
              (addr >= 0x1FFFF7E0u && (addr + len) <= 0x1FFFF800u))) {
            rsp[4] = BL_ERR_RANGE;
            break;
        }
        memcpy(&rsp[5], (const void *)addr, len);
        rsp_len = (uint16_t)(5u + len);
        break;
    }

    case BL_CMD_REBOOT:
        s_pending_rst = 1u;
        break;

    default:
        rsp[4] = BL_ERR_BAD_CMD;
        break;
    }

    usbhs_bl_send_ep2(rsp, rsp_len);
}

void HardFault_Handler(void) __attribute__((interrupt("machine")));
void HardFault_Handler(void)
{
    NVIC_SystemReset();
    while (1) {
    }
}

int main(void)
{
    board_safe_gpio_init();
    systick_init();
    page_cache_reset();

    /* Inspect reset cause & shared RAM mailbox */
    uint8_t is_por = (RCC_GetFlagStatus(RCC_FLAG_PORRST) != RESET) ? 1u : 0u;
    RCC_ClearFlag();

    ampcat_boot_mailbox_t *mb = AMPCAT_BOOT_MAILBOX;
    if (is_por) {
        mb->stay_magic = 0u;
        mb->fail_magic = AMPCAT_MAILBOX_FAIL_MAGIC;
        mb->boot_fails = 0u;
    }

    if (mb->stay_magic == AMPCAT_MAILBOX_STAY_MAGIC) {
        mb->stay_magic = 0u;
        s_stay_reason |= BL_STAY_MAILBOX;
    }

    if (mb->fail_magic == AMPCAT_MAILBOX_FAIL_MAGIC &&
        mb->boot_fails >= AMPCAT_MAX_BOOT_FAILS) {
        s_stay_reason |= BL_STAY_BOOT_FAILS;
    }

    if (!app_is_valid(NULL)) {
        s_stay_reason |= BL_STAY_NO_APP;
    }

    /* Bring up USBHS Bootloader (VID 4348, PID 55E0, "AmpCat Bootloader") */
    usbhs_bl_init(g_clock_from_hse);

    uint32_t boot_start_ms = millis();
    uint32_t last_led_ms   = 0u;

    while (1) {
        /* 1. Process incoming USB command in main loop (safe for Flash writes) */
        if (g_ep2_rx_ready) {
            handle_usb_command(g_ep2_rx_buf, g_ep2_rx_len);
            /* Wait until host reads response (with safety timeout) before re-arming RX */
            uint32_t t0 = millis();
            while (usbhs_bl_ep2_tx_busy() && (millis() - t0) < 500u) {
            }
            usbhs_bl_rearm_ep2_rx();

            if (s_pending_boot) {
                delay_ms(30);
                mb->fail_magic = AMPCAT_MAILBOX_FAIL_MAGIC;
                mb->boot_fails = 1u;
                jump_to_app();
            }
            if (s_pending_rst) {
                delay_ms(30);
                usbhs_bl_deinit();
                delay_ms(20);
                NVIC_SystemReset();
            }
        }

        /* 2. Auto-boot App after 2.0 s capture window if no stay condition */
        uint32_t now = millis();
        if (s_stay_reason == 0u && (now - boot_start_ms) >= 2000u) {
            if (mb->fail_magic != AMPCAT_MAILBOX_FAIL_MAGIC) {
                mb->fail_magic = AMPCAT_MAILBOX_FAIL_MAGIC;
                mb->boot_fails = 0u;
            }
            mb->boot_fails++;
            jump_to_app();
        }

        /* 3. Gentle WS2812 status LED update (~25 Hz) */
        if ((now - last_led_ms) >= 40u) {
            last_led_ms = now;
            if ((now - s_activity_ms) < 120u && (s_stay_reason & BL_STAY_HOST)) {
                /* Active USB flashing: dim green */
                ws2812_set_rgb(0, 18, 4);
            } else {
                /* Triangle breathing wave (0..16) */
                uint32_t phase = (now / 40u) % 32u;
                uint8_t br = (uint8_t)(phase < 16u ? phase : (32u - phase));
                if (br < 2u) br = 2u;
                if (g_usb_configured) {
                    /* Enumerated & ready: dim cyan */
                    ws2812_set_rgb(0, br, (uint8_t)(br + 4u));
                } else {
                    /* Waiting for USB enumeration: dim purple */
                    ws2812_set_rgb(br, 0, (uint8_t)(br + 4u));
                }
            }
        }
    }
}
