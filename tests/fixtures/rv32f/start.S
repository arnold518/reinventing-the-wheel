# Start-up for the core test programs (tests/fixtures/rv32f): a stack at the
# top of the 16 KB image, main, then EBREAK with main's result in a0.
.section .text.start,"ax",@progbits
.globl _start
_start:
    lui sp, 4
    call main
    ebreak
1:  jal zero, 1b
