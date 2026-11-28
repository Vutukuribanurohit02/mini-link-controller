# STM32L4S5 bridge / fault injector for the B-L4S5I-IOT01A.
#   make            -> build/bridge.bin (copy it onto the DIS_L4S5VI drive to flash)
#   make flash DRIVE=/mnt/d   (WSL: copies the .bin onto the ST-LINK drive)
PREFIX ?= arm-none-eabi-
CC      = $(PREFIX)gcc
OBJCOPY = $(PREFIX)objcopy
SIZE    = $(PREFIX)size
CMSIS   = ../cmsis
B       = build

CPU     = -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
CFLAGS  = $(CPU) -std=c11 -O2 -g -Wall -Wextra -Werror -Wconversion -Wno-sign-conversion \
          -ffunction-sections -fdata-sections -DSTM32L4S5xx \
          -I$(CMSIS)/core -I$(CMSIS)/device
# vendor CMSIS code is compiled without our warning set
VFLAGS  = $(CPU) -std=c11 -O2 -g -ffunction-sections -fdata-sections -DSTM32L4S5xx \
          -I$(CMSIS)/core -I$(CMSIS)/device
LDFLAGS = $(CPU) -Tlink.ld -Wl,--gc-sections -Wl,-Map=$(B)/bridge.map -specs=nano.specs -specs=nosys.specs -Wl,--no-warn-rwx-segments

all: $(B)/bridge.bin

$(B)/main.o: main.c | $(B)
	$(CC) $(CFLAGS) -c $< -o $@
$(B)/system.o: $(CMSIS)/device/system_stm32l4xx.c | $(B)
	$(CC) $(VFLAGS) -c $< -o $@
$(B)/startup.o: $(CMSIS)/device/startup_stm32l4s5xx.s | $(B)
	$(CC) $(CPU) -c $< -o $@
$(B)/bridge.elf: $(B)/main.o $(B)/system.o $(B)/startup.o link.ld
	$(CC) $(LDFLAGS) $(B)/main.o $(B)/system.o $(B)/startup.o -o $@
	$(SIZE) $@
$(B)/bridge.bin: $(B)/bridge.elf
	$(OBJCOPY) -O binary $< $@
	@echo "bridge.bin: $$(stat -c %s $@) bytes"
$(B):
	mkdir -p $(B)

DRIVE ?= /mnt/d
flash: $(B)/bridge.bin
	cp $(B)/bridge.bin $(DRIVE)/ && sync && echo "copied to $(DRIVE); the ST-LINK flashes and resets the board"

clean:
	rm -rf $(B)
.PHONY: all flash clean
