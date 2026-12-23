PREFIX  := riscv64-unknown-elf-
CC      := $(PREFIX)gcc
OBJCOPY := $(PREFIX)objcopy
OBJDUMP := $(PREFIX)objdump
SIZE    := $(PREFIX)size

SDK_DIR   := ../sdk/ch32v30x
BUILD_DIR := build
TARGET    := $(BUILD_DIR)/ampcat_bootloader

CFLAGS := \
	--specs=picolibc.specs \
	-march=rv32imafc_zicsr_zifencei \
	-mabi=ilp32f \
	-msmall-data-limit=8 \
	-Os -g \
	-ffunction-sections -fdata-sections \
	-fno-common -fmessage-length=0 \
	-Wall -Wextra -Wno-unused-parameter \
	-DCH32V30x_D8C \
	-I. \
	-I$(SDK_DIR)/Core \
	-I$(SDK_DIR)/Peripheral/inc

ASFLAGS := \
	-march=rv32imafc_zicsr_zifencei \
	-mabi=ilp32f \
	-x assembler-with-cpp

LDFLAGS := \
	-march=rv32imafc_zicsr_zifencei \
	-mabi=ilp32f \
	--specs=picolibc.specs \
	-nostartfiles \
	-T bootloader.ld \
	-Wl,--gc-sections \
	-Wl,-Map=$(TARGET).map

C_SRCS := \
	main.c \
	system_bootloader.c \
	usbhs_bl.c \
	$(SDK_DIR)/Core/core_riscv.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_rcc.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_gpio.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_spi.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_flash.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_dbgmcu.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_misc.c

S_SRCS := \
	startup_bootloader.S

OBJS := \
	$(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(C_SRCS))) \
	$(patsubst %.S,$(BUILD_DIR)/%.o,$(notdir $(S_SRCS)))

VPATH := .:$(SDK_DIR)/Core:$(SDK_DIR)/Peripheral/src

.PHONY: all clean

all: $(TARGET).bin $(TARGET).hex
	@$(SIZE) $(TARGET).elf
	@BIN_SIZE=$$(stat -c%s $(TARGET).bin); \
	echo "Binary size: $$BIN_SIZE bytes (limit: 16384 bytes)"; \
	if [ $$BIN_SIZE -gt 16384 ]; then echo "ERROR: Exceeds 16 KB!"; exit 1; fi

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: %.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: %.S | $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJS) bootloader.ld
	$(CC) $(OBJS) $(LDFLAGS) -o $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(TARGET).hex: $(TARGET).elf
	$(OBJCOPY) -O ihex $< $@

clean:
	rm -rf $(BUILD_DIR)
