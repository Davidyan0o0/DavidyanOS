[BITS 32]


extern exception_handler
extern resume_frame


%macro ISR_NO_ERROR 1
global isr%1
isr%1:
    cli
    push dword 0
    push dword %1
    jmp exception_common
%endmacro


%macro ISR_ERROR 1
global isr%1
isr%1:
    cli
    push dword %1
    jmp exception_common
%endmacro

exception_common:
    cld
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov edx,esp
    and esp,-16
    push dword [edx+12] ; CS
    push dword [edx+8]  ; EIP
    push dword [edx+4]  ; error
    push dword [edx]    ; vector
    call exception_handler
    ; A faulted user frame is abandoned, not retried.
    jmp resume_frame

ISR_NO_ERROR 0
ISR_NO_ERROR 1
ISR_NO_ERROR 2
ISR_NO_ERROR 3
ISR_NO_ERROR 4
ISR_NO_ERROR 5
ISR_NO_ERROR 6
ISR_NO_ERROR 7
ISR_ERROR 8
ISR_NO_ERROR 9
ISR_ERROR 10
ISR_ERROR 11
ISR_ERROR 12
ISR_ERROR 13
ISR_ERROR 14
ISR_NO_ERROR 15
ISR_NO_ERROR 16
ISR_ERROR 17
ISR_NO_ERROR 18
ISR_NO_ERROR 19
ISR_NO_ERROR 20
ISR_ERROR 21
ISR_NO_ERROR 22
ISR_NO_ERROR 23
ISR_NO_ERROR 24
ISR_NO_ERROR 25
ISR_NO_ERROR 26
ISR_NO_ERROR 27
ISR_NO_ERROR 28
ISR_NO_ERROR 29
ISR_ERROR 30
ISR_NO_ERROR 31
