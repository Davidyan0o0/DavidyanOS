[BITS 32]


global irq0
global irq1
global irq12
global task_yield
global syscall_entry
global resume_frame


extern timer_handler
extern keyboard_handler
extern mouse_handler
extern task_switch
extern task_syscall

%macro SAVE 0
    pusha
    cld
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
%endmacro

irq0:
    SAVE
    mov ebx,esp
    and esp,-16
    call timer_handler
    mov esp,ebx
    mov al,0x20
    out 0x20,al
    jmp schedule

task_yield:
    SAVE
schedule:
    mov edx,task_switch
    jmp dispatch

syscall_entry:
    SAVE
    mov edx,task_syscall
dispatch:
    mov eax,esp
    and esp,-16
    sub esp,12
    push eax
    call edx
resume_frame:
    mov esp,eax
restore:
    ; A user return must not inherit kernel segment selectors.
    test byte [esp+36],3
    jz .kernel
    mov ax,0x23
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
.kernel:
    popa
    iretd

%macro INPUT_IRQ 2
irq%1:
    SAVE
    mov ebx,esp
    and esp,-16
    call %2
    mov esp,ebx
    mov al,0x20
%if %1 >= 8
    out 0xA0,al
%endif
    out 0x20,al
    jmp restore
%endmacro

INPUT_IRQ 1,keyboard_handler
INPUT_IRQ 12,mouse_handler
