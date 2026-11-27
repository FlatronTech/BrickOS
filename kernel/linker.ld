SECTIONS
{
    . = 0x100000;
    .text 0x100000 : {
        KEEP(*(.multiboot))
        *(.text*)
    }

    .rodata : {
        *(.rodata*)
        *(.rdata*)
    }

    .data : {
        *(.data*)
    }

    .stack : {
        *(.stack)
    }

    . = ALIGN(4);
    __bss_start = .;
    ___bss_start = .;
    .bss : {
        *(.bss*)
        *(COMMON)
    }
    __bss_end = .;
    ___bss_end = .;

    /DISCARD/ : {
        *(.eh_frame*)
        *(.comment)
        *(.debug*)
        *(.reloc*)
    }
}
