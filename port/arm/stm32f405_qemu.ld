/*
 * nornOS on QEMU's Netduino Plus 2 (BOARD=netduinoplus2): the STM32F405's 1 MB of flash
 * from 0x08000000 (QEMU loads the ELF there), data, heap and stacks in its 128 KB of SRAM
 * (the 64 KB of CCM are not used). One flash region: the model has no flash interface, so
 * no hal/flash.h area is set aside.
 */

MEMORY
{
    flash (rx)  : ORIGIN = 0x08000000, LENGTH = 1024K
    sram  (rwx) : ORIGIN = 0x20000000, LENGTH = 128K
}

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

    /* The idle task (main) below the handlers' 2 KB at the top of SRAM, its 2 KB below them. */
    _heap_start = .;
    _isr_stack_top = ORIGIN(sram) + LENGTH(sram);
    _stack_top = _isr_stack_top - 2K;
    _heap_end = _stack_top - 2K;
    ASSERT(_heap_start <= _heap_end, "stm32f405_qemu.ld: .data, .bss and .noinit leave no room for main's stack")

    /DISCARD/ :
    {
        *(.ARM.attributes)
        *(.comment)
    }
}
