#ifndef __AMPCAT_BOOT_SHARED_H__
#define __AMPCAT_BOOT_SHARED_H__

#include <stdint.h>

/* CH32V305GBU6 Flash Layout (128 KB: 0x08000000 .. 0x0801FFFF)
 *   0x08000000 .. 0x08003FFF : 16 KB  USBHS Bootloader (never erased by bootloader)
 *   0x08004000 .. 0x0801EBFF : 107 KB Application binary (exec alias 0x00004000)
 *   0x0801EC00 .. 0x0801EFFF : 1 KB   App metadata descriptor (256-byte page at 0x0801EC00)
 *   0x0801F000 .. 0x0801FFFF : 4 KB   Calibration & persistent config (untouched by OTA)
 */
#define AMPCAT_BL_VERSION       0x0100u
#define AMPCAT_FLASH_BASE       0x08000000u
#define AMPCAT_APP_EXEC_ADDR    0x00004000u
#define AMPCAT_APP_FLASH_ADDR   0x08004000u
#define AMPCAT_APP_MAX_SIZE     0x0001AC00u  /* 107 KB */
#define AMPCAT_APP_META_ADDR    0x0801EC00u
#define AMPCAT_CAL_FLASH_ADDR   0x0801F000u
#define AMPCAT_FLASH_PAGE_SIZE  256u

#define AMPCAT_META_MAGIC       0x4C424341u  /* "ACBL" */

typedef struct {
    uint32_t magic;
    uint32_t app_size;
    uint32_t app_crc32;
    uint32_t meta_version;
} ampcat_app_meta_t;

/* Shared No-Init Boot Mailbox at top 256 B of 32 KB SRAM */
#define AMPCAT_MAILBOX_ADDR         0x20007F00u
#define AMPCAT_MAILBOX_STAY_MAGIC   0xB007AC01u
#define AMPCAT_MAILBOX_FAIL_MAGIC   0xFA11AC01u
#define AMPCAT_MAX_BOOT_FAILS       3u

typedef struct {
    volatile uint32_t stay_magic;  /* App writes AMPCAT_MAILBOX_STAY_MAGIC + NVIC_SystemReset() to enter BL */
    volatile uint32_t fail_magic;  /* AMPCAT_MAILBOX_FAIL_MAGIC when boot_fails is valid */
    volatile uint32_t boot_fails;  /* Incremented by BL before jumping; App clears to 0 once healthy */
    volatile uint32_t reserved;
} ampcat_boot_mailbox_t;

#define AMPCAT_BOOT_MAILBOX ((ampcat_boot_mailbox_t *)AMPCAT_MAILBOX_ADDR)

/* Bootloader USB Protocol (EP2 OUT 0x02 / EP2 IN 0x82, 64-byte packets) */
#define BL_REQ_MAGIC0   0xACu
#define BL_REQ_MAGIC1   0xB0u
#define BL_RSP_MAGIC0   0xACu
#define BL_RSP_MAGIC1   0xB1u

#define BL_CMD_INFO     0x01u
#define BL_CMD_ERASE    0x02u
#define BL_CMD_WRITE    0x03u
#define BL_CMD_COMMIT   0x04u
#define BL_CMD_BOOT     0x05u
#define BL_CMD_READ     0x06u
#define BL_CMD_REBOOT   0x07u

#define BL_OK           0x00u
#define BL_ERR_BAD_CMD  0x01u
#define BL_ERR_RANGE    0x02u
#define BL_ERR_ALIGN    0x03u
#define BL_ERR_FLASH    0x04u
#define BL_ERR_CRC      0x05u
#define BL_ERR_NO_APP   0x06u

#define BL_STAY_NO_APP      (1u << 0)
#define BL_STAY_MAILBOX     (1u << 1)
#define BL_STAY_BOOT_FAILS  (1u << 2)
#define BL_STAY_HOST        (1u << 3)

#endif
