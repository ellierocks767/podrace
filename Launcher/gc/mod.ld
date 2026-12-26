SECTIONS {
 . = 0;
 .text : { *(.text .text.*) }
 .rodata : { *(.rodata .rodata.* .data.rel.ro .data.rel.ro.*) }
 .modptr : { *(.modptr) }
 /DISCARD/ : { *(.comment .eh_frame .note*) }
}
