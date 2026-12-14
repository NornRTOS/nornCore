/*
 * nornOS on QEMU's MPS2 AN505: the image in the code SSRAM through its secure alias at
 * 0x10000000 (where the model's initial VTOR points), data and stacks in SSRAM-1 through
 * its secure alias at 0x38000000. QEMU's loader places the ELF segments by their load
 * addresses, so the image needs no conversion.
 */

MEMORY
{
    code (rwx) : ORIGIN = 0x10000000, LENGTH = 4M
    sram (rwx) : ORIGIN = 0x38000000, LENGTH = 2M
}

ENTRY(_start)

SECTIONS
{
    .vectors :
    {
        KEEP(*(.vectors))
    } > code

    .text :
    {
        *(.text .text.*)
        *(.glue_7 .glue_7t)
        . = ALIGN(4);
    } > code

    .rodata :
    {
        . = ALIGN(4);
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > code

    .ARM.exidx :
    {
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
    } > code

    .data :
    {
        . = ALIGN(4);
        _data_start = .;
        *(.ramfunc .ramfunc.*)
        *(.data .data.*)
        . = ALIGN(4);
        _data_end = .;
    } > sram AT > code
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

    /* The idle task (main) below the handlers' 4 KB at the top of SRAM. */
    _heap_start = .;
    _isr_stack_top = ORIGIN(sram) + LENGTH(sram);
    _stack_top = _isr_stack_top - 4K;

    /DISCARD/ :
    {
        *(.ARM.attributes)
        *(.comment)
    }
}
