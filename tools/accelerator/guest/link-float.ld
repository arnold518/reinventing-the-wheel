OUTPUT_ARCH(riscv)
ENTRY(_start)
MEMORY { ram (rwx) : ORIGIN = 0, LENGTH = 256K }
PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }
SECTIONS {
 .text : { KEEP(*(.text.start)) *(.text .text.*) } > ram :text
 .rodata : { *(.rodata .rodata.*) } > ram :text
 .data : { *(.data .data.*) *(.sdata .sdata.*) } > ram :data
 .bss (NOLOAD) : { . = ALIGN(4); __bss_start = .; *(.bss .bss.*) *(.sbss .sbss.*) *(COMMON) . = ALIGN(4); __bss_end = .; } > ram :data
 /* The float guests (campaign 2): the FP32 MLP weights take 196 KB, so the
    image may reach 0x3c000; the stack below 0x3e000 keeps 8 KB. */
 ASSERT(. < 0x3c000, "float guest image overlaps the stack (8 KB below 0x3e000)")
}
