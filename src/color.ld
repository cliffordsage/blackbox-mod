/* The colours' add-on (src/color.c), behind the cave: build.sh passes its address (the end of out/cave.bin) and takes the cave's functions from out/cave.elf. */
SECTIONS {
  . = COLOR_ORG;
  .color : { *(.text .text.* .rodata .rodata.*) }
  /DISCARD/ : { *(.data .data.* .bss .bss.* COMMON .ARM.exidx* .comment .note*) }
}
