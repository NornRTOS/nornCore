/*
 * nornOS on the RP2350: the sections. The memory regions come first, from the layout
 * file arch.mk prepends (mem_rp2350.ld: one image, the whole chip; mem_rp2350_core0.ld
 * and mem_rp2350_core1.ld: one image per core, AMP): "flash" holds the vector table, the
 * code and the constants and .data's load address (the QSPI flash, executed in place
 * through the XIP cache from 0x10000000, where the ROM finds the vector table and the
 * IMAGE_DEF block of port_start.S in the first 4 KB; SRAM for core 1's AMP image),
 * "sram" the data, the heap and the idle task's stack (main runs on its top), and
 * "isr_stack" the handler stack (MSP; a scratch bank of its own), "retain" the 4 KB that
 * a deep sleep keeps (POWER_RTC_DATA). .data is copied in by _start, .bss cleared,
 * .noinit and .power.data left alone (the panic record survives a reset).
 */

ENTRY(_start)

SECTIONS
{
    .vectors :
    {
        KEEP(*(.vectors))
    } > flash

    .text :
    {
        *(.text .text.*)
        *(.glue_7 .glue_7t)
        . = ALIGN(4);
    } > flash

    .rodata :
    {
        . = ALIGN(4);
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > flash

    .ARM.exidx :
    {
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
    } > flash

    /* .data, and with it the code that must run from SRAM (.ramfunc: the flash write
       sequence of hal/arm/flash.c, while XIP is off), copied in by _start. */
    .data :
    {
        . = ALIGN(4);
        _data_start = .;
        *(.ramfunc .ramfunc.*)
        *(.data .data.*)
        . = ALIGN(4);
        _data_end = .;
    } > sram AT > flash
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
    _heap_start = .;
    _stack_top = ORIGIN(sram) + LENGTH(sram);

    /* Kept through a deep sleep (hal/power.h, POWER_RTC_DATA): its own region in SRAM
       bank 1, which the sleep leaves powered; neither copied nor cleared by _start. */
    .power.data (NOLOAD) :
    {
        . = ALIGN(4);
        *(.power.data .power.data.*)
        . = ALIGN(4);
    } > retain
    _isr_stack_top = ORIGIN(isr_stack) + LENGTH(isr_stack);

    /DISCARD/ :
    {
        *(.ARM.attributes)
        *(.comment)
    }
}
