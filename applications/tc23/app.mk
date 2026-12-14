# The fault record of core 1 in an AMP build (hal/amp.h, amp_coreFault): core 1 faults on
# purpose and core 0 reads the record. Board only (port/CONTRACT.md, AMP).
BOARD       = pico2w
ONLY_BOARDS = pico2w esp32
NO_QEMU     = 1
AMP_CORE1   = core1
