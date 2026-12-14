/* AMP, core 0 image: the flash, the lower 384 KB of SRAM, scratch Y for its handler stack.
   Core 1's image (mem_rp2350_core1.ld) is embedded in this one and copied to its 88 KB
   window by rtos_port_startAppCpu; the 8 KB above that window are the shared memory of
   hal/amp.c (hal/amp.h), the 32 KB above those stay free (the black box's clock record
   at 0x20078000 among them). */
MEMORY
{
    flash     (rx)  : ORIGIN = 0x10000000, LENGTH = 4M
    sram      (rwx) : ORIGIN = 0x20000000, LENGTH = 380K
    retain    (rw)  : ORIGIN = 0x2005F000, LENGTH = 4K    /* POWER_RTC_DATA (hal/power.h; a deep sleep is not for an AMP pair) */
    isr_stack (rw)  : ORIGIN = 0x20081000, LENGTH = 4K    /* scratch Y */
}
_amp_core1_start = 0x20060000;
_amp_core1_size  = 0x16000;
_shared_start    = 0x20076000;
_shared_size     = 0x2000;
