/*
 * nornOS on the STM32F401CC (BOARD=blackpill_f401): the image in the internal flash from
 * 0x08000000, where the chip boots with BOOT0 low (RM0368 2.4), data, heap and stacks in
 * the 64 KB SRAM.
 *
 * The flash is sectors of 16, 16, 16, 16, 64 and 128 KB; hal/flash.h's two blocks are
 * sectors 1 and 2 (0x08004000, 32 KB), the only small sectors that are not the vector
 * table's. The image goes around them: the vector table and as much code as fits in
 * sector 0 (flash0), the rest from sector 3 on (flash1). The linker runs with
 * --enable-non-contiguous-regions (arch.mk), so the code that does not fit in flash0
 * moves on to flash1 by itself, a whole input section at a time. The upload writes the
 * two regions as two images (arch.mk, tools/dfu_upload.sh): one flat binary would fill
 * the 32 KB between them with zeros and wipe the area at every upload.
 */

MEMORY
{
    flash0 (rx) : ORIGIN = 0x08000000, LENGTH = 16K
    store  (r)  : ORIGIN = 0x08004000, LENGTH = 32K
    flash1 (rx) : ORIGIN = 0x0800C000, LENGTH = 208K
    sram  (rwx) : ORIGIN = 0x20000000, LENGTH = 64K
}

ENTRY(_start)

SECTIONS
{
    .vectors :
    {
        KEEP(*(.vectors))
    } > flash0

    .text0 :
    {
        *(.text .text.*)
        . = ALIGN(4);
    } > flash0

    .text :
    {
        *(.text .text.*)
        *(.glue_7 .glue_7t)
        . = ALIGN(4);
    } > flash1

    .rodata :
    {
        . = ALIGN(4);
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > flash1

    .ARM.exidx :
    {
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
    } > flash1

    .data :
    {
        . = ALIGN(4);
        _data_start = .;
        *(.ramfunc .ramfunc.*)
        *(.data .data.*)
        . = ALIGN(4);
        _data_end = .;
    } > sram AT > flash1
    _data_lma = LOADADDR(.data);

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } > sram

    .noinit (NOLOAD) :
    {
        . = ALIGN(4);
        *(.noinit .noinit.*)
        . = ALIGN(4);
    } > sram

    /* POWER_RTC_DATA (hal/power.h): SRAM, which Standby does not keep; power_deepSleep
       copies it into the RTC's 20 backup registers and the boot out of Standby copies it
       back (hal/arm/power_stm32f4.c), so it may hold 80 bytes at most. */
    .power.data (NOLOAD) :
    {
        . = ALIGN(4);
        _power_data_start = .;
        *(.power.data .power.data.*)
        . = ALIGN(4);
        _power_data_end = .;
    } > sram
    ASSERT(_power_data_end - _power_data_start <= 80, "stm32f401.ld: POWER_RTC_DATA holds more than the RTC's 80 bytes of backup registers")

    /* The idle task (main) below the handlers' 2 KB at the top of SRAM, its 2 KB below them. */
    _heap_start = .;
    _isr_stack_top = ORIGIN(sram) + LENGTH(sram);
    _stack_top = _isr_stack_top - 2K;
    _heap_end = _stack_top - 2K;
    ASSERT(_heap_start <= _heap_end, "stm32f401.ld: .data, .bss and .noinit leave no room for main's stack")

    /DISCARD/ :
    {
        *(.ARM.attributes)
        *(.comment)
    }
}
