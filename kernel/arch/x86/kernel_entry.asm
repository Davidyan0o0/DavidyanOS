[BITS 32]

global _start
extern kernel_main
extern _bss_start, _bss_end, _stack_top

section .text.entry progbits alloc exec nowrite align=16
_start:
    cli
    cld
    mov esp,_stack_top

    ; The flat binary does not contain the zero-initialized ELF section.
    xor eax,eax
    mov edi,_bss_start
    mov ecx,_bss_end
    sub ecx,edi
    rep stosb

    call kernel_main
    cli

halt:

    hlt
    jmp halt
