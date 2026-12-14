# Tickless idle in an SMP build (RTOS_CFG_SMP with RTOS_CFG_TICKLESS): core 0 sleeps past
# the tick only while core 1 is idle, and lets the lock go for the sleep; an interrupt on
# core 1 meanwhile has core 0 count the ticks first. Board and Espressif's QEMU (two cores).
BOARD       = pico2w
ONLY_BOARDS = pico2w esp32
