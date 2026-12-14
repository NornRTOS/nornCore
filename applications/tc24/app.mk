# The sleeps of hal/power.h (RP2350, STM32F4): three light sleeps (dormant) with the tick and the
# always-on timer agreeing and the console coming back, then three deep sleeps of 2 s with
# a record kept in POWER_RTC_DATA. Board only.
BOARD       = pico2w
ONLY_BOARDS = pico2w blackpill_f401
NO_QEMU     = 1
