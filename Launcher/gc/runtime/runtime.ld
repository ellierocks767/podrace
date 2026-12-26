SECTIONS {
    . = 0x81800000;
    .image : {
        KEEP(*(.header))
        *(.text*)
        *(.rodata*)
        *(.data.rel.ro*)
        . = ALIGN(32);
    }
    /DISCARD/ : { *(.comment) *(.modptr) *(.eh_frame*) *(.note*) }
}
