/* ESP32-S3, one core. The internal SRAM is one memory on two addresses: 0x40378000 + X
   (instruction bus) is 0x3FC88000 + X (data bus), so IRAM and DRAM must not alias each
   other: IRAM takes the first 96 KB, DRAM starts where IRAM's data alias ends
   (0x40390000 - 0x40378000 + 0x3FC88000) and stops well below the ROM's data and stack at
   0x3FCE9710. SRAM0 (0x40370000..0x40378000, instructions only, the I-cache's) is left
   alone. nornInternal/nornCore/port_plan.md. */
MEMORY
{
    iram (RWX) : ORIGIN = 0x40378000, LENGTH = 0x18000
    dram (RW)  : ORIGIN = 0x3FCA0000, LENGTH = 0x40000
}
_shared_start = 0;
_shared_size = 0;
