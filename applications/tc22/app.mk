# SysTick in an SMP build (RTOS_CFG_SMP): the per core exception outside the NVIC table
# takes the kernel lock and makes the switch its tail asks for, on either core. Board only.
BOARD       = pico2w
ONLY_BOARDS = pico2w
