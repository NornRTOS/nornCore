/* ESP32-S3 flash windows (see mem_flash.ld for the ESP32): the data bus window into the
   cache at 0x3C000000, the instruction bus window at 0x42000000. Code in flash is
   nornInternal/nornCore/port_plan.md step 2; the regions exist so that esp32.ld links. */
MEMORY
{
    drom (R)   : ORIGIN = 0x3C000000, LENGTH = 0x800000
    irom (RX)  : ORIGIN = 0x42000000, LENGTH = 0x800000
    flash (RX) : ORIGIN = @FLASH_BASE@, LENGTH = 0x300000
    rtc_slow (RW) : ORIGIN = 0x50000000, LENGTH = 0x2000     /* kept through deep sleep (hal/power.h) */
}
FLASH_BASE = @FLASH_BASE@;
