# hal/flash.h in an SMP build (pico2w_plan.md, after step 5): the other core is parked
# while the flash is unreadable, also when it is waiting for the kernel lock. Board only.
BOARD       = pico2w
ONLY_BOARDS = pico2w esp32
# Board only: QEMU's esp32 machine does not stall the APP CPU around a flash write as the
# chip does, so core 1 makes no progress there (2026-12-10).
NO_QEMU     = 1
