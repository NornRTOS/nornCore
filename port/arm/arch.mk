# Arm Cortex-M: the Raspberry Pi Pico 2 W (RP2350, two Cortex-M33) today; QEMU's
# mps2-an505 and other Cortex-M chips come through the same port with another SoC file
# (nornInternal/nornCore/pico2w_plan.md). Toolchain: Arm GNU Toolchain (arm-none-eabi)
# under ARM_ROOT, images as UF2 for the RP2350's BOOTSEL loader, no pico-sdk, no picotool.
#
#   make APP=hello BOARD=pico2w upload              the UF2 to the BOOTSEL drive (a running nornRTOS
#                                                   image with the USB console is restarted into
#                                                   the loader by opening its port at 1200 baud)
#   make APP=hello BOARD=pico2w monitor             the USB console (PICO_CONSOLE=uart0: UART0 on
#                                                   GP0/GP1 through an adapter, PORT=/dev/ttyUSB0)

ifeq ($(BOARD),pico2w)
  # CPU_MHZ: 150 from PLL_SYS on the 12 MHz crystal (the chip's rated clock), or 12 to run
  # straight from the crystal (soc_rp2350.c). The peripheral clock follows the CPU clock.
  CPU_MHZ ?= 150
  F_CPU   = $(CPU_MHZ)000000UL
  SOC     = rp2350
  SOC_CFLAGS = -DPORT_SOC_RP2350=1
  CORE    = -mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16
  # The UF2 is addressed absolutely (family 0xe48bff57): at the start of flash, where the
  # ROM finds the image, or into partition A of an OTA build (UF2_BASE). The rp2350-arm-s
  # family (0xe48bff59) would be the one for the ROM's own partition targeting, but the ROM
  # refused ours into the partitions of tools/pt_rp2350.py (2026-12-10), and absolute
  # addressing does the same job for a cable upload.
  UF2_FAMILY = 0xe48bff57
  IMAGE_BASE = 0x10000000           # XIP flash: where the image runs (linked here, mapped here by the ROM)
  UF2_BASE   = 0x10000000           # where the UF2 is written
  # The console: the board has no USB-UART bridge, so the default is the USB CDC-ACM port
  # (hal/arm/usb_cdc.c, UART_CFG_USB_CDC); PICO_CONSOLE=uart0 is UART0 on GP0/GP1 for an
  # adapter or a debug probe. An application may also set UART_CFG_USB_CDC itself.
  PICO_CONSOLE ?= usb
  ifeq ($(PICO_CONSOLE),usb)
    ifneq ($(AMP_CORE),1)
      SOC_CFLAGS += -DUART_CFG_USB_CDC=1    # core 1 of an AMP pair has no console (port_arm.c)
    endif
  else
    # Its own objects: make does not see a flag change.
    BUILD := $(BUILD)-$(PICO_CONSOLE)
    BUILD_SUFFIX = -$(PICO_CONSOLE)
  endif
  # Memory layout (the mem_rp2350*.ld files, prepended to rp2350.ld): the whole chip for
  # one image, or a part per core with AMP. An application that runs a second image on
  # core 1 sets AMP_CORE1 = <subdir> in its app.mk (a directory under the application with
  # its own sources and rtos_config.h); that image is built first with the core 1 layout
  # (AMP_CORE=1, a flat binary) and embedded in the core 0 image (hal/amp.h).
  ifdef AMP_CORE1
    MEMLD = mem_rp2350_core0.ld
    SOC_CFLAGS += -DPORT_AMP_CORE=0
  else ifeq ($(AMP_CORE),1)
    MEMLD = mem_rp2350_core1.ld
    SOC_CFLAGS += -DPORT_AMP_CORE=1
  else
    MEMLD = mem_rp2350.ld
  endif
  LDS = $(BUILD)/rp2350.ld
$(LDS): port/arm/$(MEMLD) port/arm/rp2350.ld $(MAKEFILE_LIST)
	@mkdir -p $(BUILD)
	cat port/arm/$(MEMLD) port/arm/rp2350.ld > $@
  # OTA=1 (hal/ota.h, hal/arm/ota.c; nornInternal/nornCore/pico2w_plan.md "hal/ota.h"): the
  # same image, plus the ROM's partition table (tools/pt_rp2350.py: an A/B pair, the store at
  # the top) and the signed, try-before-you-buy flagged image file for ota_write
  # (tools/ota_image.py --tbyb). The build lands in build/<app>-pico2w-ota with Monocypher
  # (boot/) for the signature check. The UF2 of an OTA build carries three regions: the table,
  # the image into partition A and a blank first sector for partition B, so that whatever an
  # earlier update left in B is unbootable and the ROM boots A (`make OTA=1 upload`, one
  # visit to the BOOTSEL drive).
  ifeq ($(OTA),1)
    ifneq ($(AMP_CORE),1)
      SOC_CFLAGS += -DPORT_OTA_SLOTS=1
      INC += -Iboot
      HAL_SRC += boot/monocypher.c boot/monocypher-ed25519.c
      OTA_KEY ?= ota_key.pem
      OTA_LAYOUT = 1
      NOTA     = $(TARGET).nota
      PT_BIN   = $(BUILD)/pt.bin
      BLANK    = $(BUILD)/blank_sector.bin
      UF2_A    = 0x10001000           # partition A (tools/pt_rp2350.py)
      UF2_B    = 0x101FF000           # partition B
    endif
  endif
else ifeq ($(BOARD),mps2-an505)
  # Arm's MPS2+ with the AN505 image in QEMU (Cortex-M33, SYSCLK 20 MHz as the model
  # runs it): the test bench of port/arm beside the board, no upload, `make sim`.
  CPU_MHZ = 20
  F_CPU   = 20000000UL
  SOC     = mps2
  SOC_CFLAGS = -DPORT_SOC_MPS2=1
  CORE    = -mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16
  LDS     = port/arm/mps2.ld
  QEMU_MACHINE = mps2-an505
  QEMU_CPU = cortex-m33
  ifneq ($(AMP_CORE1)$(AMP_CORE),)
    $(error BOARD=mps2-an505 has one core: no AMP)
  endif
else ifeq ($(BOARD),netduinoplus2)
  # QEMU's Netduino Plus 2 (STM32F405, Cortex-M4F at the 168 MHz the model gives SysTick):
  # the STM32F4 port's test bench beside the Black Pill, `make sim`, console on USART1. The
  # model has the USARTs, TIM2..5 (update interrupts only, clocked at 1 GHz), SYSCFG and
  # EXTI; RCC, PWR, GPIO, the flash interface, the RTC, the IWDG and USB read as zero, so
  # the port runs a variant (PORT_SOC_STM32F4_QEMU, soc_stm32f4.c): no clock bring-up,
  # SysTick as the tick, TIM4 as the watchdog, the reset cause in a mark that survives the
  # reset. No hal/flash.h, no hal/power.h, no USB console.
  CPU_MHZ = 168
  F_CPU   = 168000000UL
  SOC     = stm32f4
  SOC_CFLAGS = -DPORT_SOC_STM32F4=1 -DPORT_SOC_STM32F4_QEMU=1
  CORE    = -mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16
  LDS     = port/arm/stm32f405_qemu.ld
  QEMU_MACHINE = netduinoplus2
  QEMU_CPU = cortex-m4
  ifneq ($(AMP_CORE1)$(AMP_CORE),)
    $(error BOARD=netduinoplus2 has one core: no AMP)
  endif
  ifeq ($(OTA),1)
    $(error BOARD=netduinoplus2 has no OTA layout)
  endif
else ifeq ($(BOARD),blackpill_f401)
  # WeAct's Black Pill with the STM32F401CCU6 (Cortex-M4F, 84 MHz from the PLL on the 25 MHz
  # crystal, 256 KB flash, 64 KB SRAM; nornInternal/nornCore/blackpill_f401_plan.md). The
  # image goes in through the ROM's DFU loader over the board's USB-C (tools/dfu_upload.sh:
  # a running image with the USB console is sent there at 1200 baud; otherwise plug the
  # cable in with BOOT0 held). The console is the board's own USB port (CDC-ACM on the
  # OTG FS core, hal/arm/usb_cdc.c with usb_hw_dwc2.h); F401_CONSOLE=usart1 puts it on
  # USART1, PA9 (TX) / PA10 (RX), for an adapter.
  CPU_MHZ = 84
  F_CPU   = 84000000UL
  SOC     = stm32f4
  SOC_CFLAGS = -DPORT_SOC_STM32F4=1
  CORE    = -mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16
  LDS     = port/arm/stm32f401.ld
  SOC_LDFLAGS = -Wl,--enable-non-contiguous-regions    # code spills from sector 0 to sector 3 (stm32f401.ld)
  DFU_ID  = 0483:df11
  F401_CONSOLE ?= usb
  ifeq ($(F401_CONSOLE),usb)
    SOC_CFLAGS += -DUART_CFG_USB_CDC=1
    PORT ?= /dev/serial/by-id/usb-nornRTOS_nornOS_console_blackpill_f401-if00
  else
    BUILD := $(BUILD)-$(F401_CONSOLE)
    BUILD_SUFFIX = -$(F401_CONSOLE)
  endif
  ifneq ($(AMP_CORE1)$(AMP_CORE),)
    $(error BOARD=blackpill_f401 has one core: no AMP)
  endif
  ifeq ($(OTA),1)
    $(error BOARD=blackpill_f401 has no OTA layout (blackpill_f401_plan.md))
  endif
else
  $(error port/arm/arch.mk does not know BOARD '$(BOARD)')
endif

# The USB console by its stable name (the node number moves when the board restarts while
# something still holds the old one); /dev/ttyUSB0 with an adapter on UART0.
PORT       ?= /dev/serial/by-id/usb-nornRTOS_nornOS_console_pico2w-if00
ARM_ROOT   ?= $(HOME)/dev/tools/arm-gnu-14.3
ESP_PYTHON ?= $(HOME)/dev/tools/esp-venv/bin/python     # pyserial, for monitor.py
UF2_DIR    ?= /media/$(USER)/RP2350

CC      = $(ARM_ROOT)/bin/arm-none-eabi-gcc
SIZE    = $(ARM_ROOT)/bin/arm-none-eabi-size
OBJCOPY = $(ARM_ROOT)/bin/arm-none-eabi-objcopy
AR      = $(ARM_ROOT)/bin/arm-none-eabi-ar

CFLAGS  = -std=c99 -pedantic -Wall -Wextra -Wshadow -Wundef -Wstrict-prototypes \
          -Os -g $(CORE) -DF_CPU=$(F_CPU) $(SOC_CFLAGS) $(INC) \
          -ffunction-sections -fdata-sections -fno-common -MMD -MP
# EXTRA_CFLAGS reach the assembler files too: port_start.S and port_context.S read
# PORT_CFG_BLACKBOX (the top Makefile adds them to CFLAGS only).
ASFLAGS = $(CORE) -DF_CPU=$(F_CPU) $(SOC_CFLAGS) $(INC) $(EXTRA_CFLAGS) -x assembler-with-cpp -g -MMD -MP
# --no-warn-rwx-segments: .data carries the SRAM-resident flash write code (.ramfunc) when
# an application writes the flash, so that segment is writable and executable by design.
LDFLAGS = $(CORE) -nostartfiles -nostdlib -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,-T,$(LDS) -Wl,-Map,$(TARGET).map $(SOC_LDFLAGS) $(MOD_LDFLAGS)
LDLIBS  = -lc -lgcc

ifneq ($(QEMU_MACHINE),)
image: $(TARGET).elf
	$(SIZE) $(TARGET).elf
else ifeq ($(SOC),stm32f4)
image: $(TARGET)-0.bin $(TARGET)-1.bin
	$(SIZE) $(TARGET).elf
else ifeq ($(AMP_CORE),1)
image: $(TARGET).bin
	$(SIZE) $(TARGET).elf
else
image: $(TARGET).uf2 $(NOTA)
	$(SIZE) $(TARGET).elf
endif

ifeq ($(OTA_LAYOUT),1)
# The signing key of this machine, made once (as for the ESP32); the image embeds its public half.
$(OTA_KEY) boot/ota_pubkey.h: tools/ota_keygen.py
	$(ESP_PYTHON) tools/ota_keygen.py $(OTA_KEY) boot/ota_pubkey.h
$(BUILD)/hal/arm/ota.o: boot/ota_pubkey.h
$(PT_BIN): tools/pt_rp2350.py
	@mkdir -p $(BUILD)
	python3 tools/pt_rp2350.py $@
$(BLANK):
	@mkdir -p $(BUILD)
	python3 -c "open('$@', 'wb').write(b'\xff' * 4096)"
$(NOTA): $(TARGET).bin $(OTA_KEY) tools/ota_image.py
	$(ESP_PYTHON) tools/ota_image.py --key $(OTA_KEY) --tbyb $< $@
endif

ifdef AMP_CORE1
CORE1_BUILD  = build/$(APP)-core1-$(BOARD)$(if $(EXTRA_CFLAGS),-extra)$(BUILD_SUFFIX)
CORE1_BIN    = $(CORE1_BUILD)/nornos_$(APP)-core1.bin
OBJ += $(BUILD)/amp_core1_image.o

.PHONY: core1-image
core1-image:
	$(MAKE) --no-print-directory APP=$(APP)-core1 APPDIR=$(APPDIR)/$(AMP_CORE1) BOARD=$(BOARD) \
	        AMP_CORE=1 EXTRA_CFLAGS="$(EXTRA_CFLAGS)" image

$(CORE1_BIN): core1-image

$(BUILD)/amp_core1_image.c: $(CORE1_BIN)
	@mkdir -p $(BUILD)
	python3 tools/bin2c.py $< $@ amp_core1_image

$(BUILD)/amp_core1_image.o: $(BUILD)/amp_core1_image.c
	$(CC) $(CFLAGS) -c -o $@ $<
endif

$(TARGET).elf: $(LDS)

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

# UF2 (tools/uf2.py): 256 byte payloads, each block addressed in flash, the family id
# telling the ROM which chip and core the image is for.
ifeq ($(OTA_LAYOUT),1)
$(TARGET).uf2: $(TARGET).bin $(PT_BIN) $(BLANK) tools/uf2.py
	python3 tools/uf2.py --multi $@ $(UF2_FAMILY) $(PT_BIN)@0x10000000 $<@$(UF2_A) $(BLANK)@$(UF2_B)
else
$(TARGET).uf2: $(TARGET).bin tools/uf2.py
	python3 tools/uf2.py $< $@ $(UF2_BASE) $(UF2_FAMILY)
endif

# The BOOTSEL drive (tools/pico_upload.sh): the ROM shows a drive named RP2350 that udisks
# mounts under /media/<user>. A board running an image with the USB console is sent there
# by opening its port at 1200 baud; a board with another image needs the button held while
# plugging in. The board restarts into the new image by itself.
ifneq ($(QEMU_MACHINE),)
upload:
	@echo "BOARD=$(BOARD) runs in QEMU: make sim"; exit 1
else ifeq ($(SOC),stm32f4)
# Two images, one per flash region (stm32f401.ld): sector 0 with the vector table and the
# code that fits there, and everything from sector 3 on. Sectors 1 and 2 between them are
# hal/flash.h's and no upload touches them.
$(TARGET)-0.bin: $(TARGET).elf
	$(OBJCOPY) -O binary -j .vectors -j .text0 $< $@
$(TARGET)-1.bin: $(TARGET).elf
	$(OBJCOPY) -O binary -j .text -j .rodata -j .ARM.exidx -j .data $< $@

# The ROM's DFU loader (0483:df11): both images, sector 0's last since ":leave" jumps
# through the vector table at the address written last;
# tools/dfu_upload.sh gets a board with the USB console there first.
upload: $(TARGET)-0.bin $(TARGET)-1.bin
	PYTHON=$(ESP_PYTHON) DFU_ID=$(DFU_ID) tools/dfu_upload.sh "$(if $(filter /dev/ttyUSB%,$(PORT)),,$(PORT))" $(TARGET)-1.bin@0x0800C000 $(TARGET)-0.bin@0x08000000
else
upload: $(TARGET).uf2
	PYTHON=$(ESP_PYTHON) UF2_DIR=$(UF2_DIR) tools/pico_upload.sh $< $(if $(filter /dev/ttyUSB%,$(PORT)),,$(PORT))
endif

monitor:
	$(ESP_PYTHON) tools/monitor.py $(PORT) 115200

# QEMU (apt: qemu-system-arm) runs the ELF for SIM_SECONDS (default 30) with UART0 on
# the terminal. The model's timers follow the host's wall clock, so timing tests take
# EXTRA_CFLAGS=-DTC_TOLERANCE_PERMILLE=30 under load, as for the ESP32 machines.
QEMU_ARM ?= qemu-system-arm
ifneq ($(QEMU_MACHINE),)
sim: $(TARGET).elf
	timeout --foreground $(or $(SIM_SECONDS),30) $(QEMU_ARM) -M $(QEMU_MACHINE) -cpu $(QEMU_CPU) -nographic -kernel $< ; true
else
sim:
	@echo "no simulator for BOARD=$(BOARD); QEMU runs BOARD=mps2-an505 and netduinoplus2"; exit 1
endif
