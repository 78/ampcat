PREFIX  := riscv64-unknown-elf-
CC      := $(PREFIX)gcc
OBJCOPY := $(PREFIX)objcopy
SIZE    := $(PREFIX)size

SDK_DIR   := ../sdk/ch32v30x
BL_DIR    := ../bootloader
BUILD_DIR := build
TARGET    := $(BUILD_DIR)/ampcat_firmware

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
	-I$(BL_DIR) \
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
	-T app.ld \
	-Wl,--gc-sections \
	-Wl,-Map=$(TARGET).map

C_SRCS := \
	main.c \
	usbhs_app.c \
	$(BL_DIR)/system_bootloader.c \
	$(SDK_DIR)/Core/core_riscv.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_rcc.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_gpio.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_spi.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_adc.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_dma.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_tim.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_usart.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_flash.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_dbgmcu.c \
	$(SDK_DIR)/Peripheral/src/ch32v30x_misc.c

S_SRCS := \
	$(BL_DIR)/startup_bootloader.S

OBJS := \
	$(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(C_SRCS))) \
	$(patsubst %.S,$(BUILD_DIR)/%.o,$(notdir $(S_SRCS)))

vpath %.c . $(BL_DIR) $(SDK_DIR)/Core $(SDK_DIR)/Peripheral/src
vpath %.S . $(BL_DIR)

.PHONY: all clean flash

all: $(TARGET).bin $(TARGET).hex
	@$(SIZE) $(TARGET).elf
	@BIN_SIZE=$$(wc -c < $(TARGET).bin); \
	echo "Firmware binary size: $$BIN_SIZE bytes (limit: 109568 bytes)"; \
	if [ $$BIN_SIZE -gt 109568 ]; then echo "ERROR: Exceeds 107 KB!"; exit 1; fi

$(BUILD_DIR)/%.o: %.c protocol.h measurement.h stream_queue.h $(BL_DIR)/boot_shared.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: %.S
	@mkdir -p $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJS) app.ld
	$(CC) $(OBJS) $(LDFLAGS) -o $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(TARGET).hex: $(TARGET).elf
	$(OBJCOPY) -O ihex $< $@

flash: all
	python3 ../tools/ampcat.py flash $(TARGET).bin

clean:
	rm -rf $(BUILD_DIR)
