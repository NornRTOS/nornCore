/* RP2350, one image on core 0 (and, in an SMP build, the same image on both cores): the
   whole flash, the 512 KB of striped SRAM, scratch Y for the handler stack (MSP); scratch
   X is core 1's handler stack in an SMP build (port_arm.c). rp2350.ld has the sections. */
MEMORY
{
    flash     (rx)  : ORIGIN = 0x10000000, LENGTH = 4M
    sram      (rwx) : ORIGIN = 0x20000000, LENGTH = 508K
    retain    (rw)  : ORIGIN = 0x2007F000, LENGTH = 4K    /* POWER_RTC_DATA: SRAM bank 1 stays powered in a deep sleep */
    isr_stack (rw)  : ORIGIN = 0x20081000, LENGTH = 4K    /* scratch Y */
}
