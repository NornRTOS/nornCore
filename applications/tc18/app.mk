# The hardware stack guard of the ESP32 (RTOS_CFG_STACK_GUARD): a data breakpoint on the
# bottom of the running task's stack. Board and QEMU.
BOARD       = esp32
ONLY_BOARDS = esp32 esp32s3 pico2w blackpill_f401 netduinoplus2
