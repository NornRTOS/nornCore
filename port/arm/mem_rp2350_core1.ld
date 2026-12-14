/* AMP, core 1 image: all of it in SRAM, loaded there by core 0 as a flat binary from
   0x20060000. The region rp2350.ld calls "flash" holds the vector table, the code and the
   constants, with .data's load address right after them, so that the binary is one
   piece and _start copies .data into the "sram" region as it does from the flash; the
   handler stack (MSP) is scratch X. The shared window of hal/amp.c lies above. */
MEMORY
{
    flash     (rwx) : ORIGIN = 0x20060000, LENGTH = 64K
    sram      (rwx) : ORIGIN = 0x20070000, LENGTH = 20K
    retain    (rw)  : ORIGIN = 0x20075000, LENGTH = 4K    /* POWER_RTC_DATA (unused on core 1; the section needs its region) */
    isr_stack (rw)  : ORIGIN = 0x20080000, LENGTH = 4K    /* scratch X */
}
_amp_core1_start = 0x20060000;
_amp_core1_size  = 0x16000;
_shared_start    = 0x20076000;
_shared_size     = 0x2000;
