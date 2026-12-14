# hal/flash.h on one core: erase, write, verify, the refusals, the area across a restart
# and the tick caught up after the flash stalled the chip (blackpill_f401_plan.md step 4).
# Board only: the area is real flash.
BOARD       = blackpill_f401
ONLY_BOARDS = blackpill_f401 pico2w
NO_QEMU     = 1
