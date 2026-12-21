[BITS 16]
org 0x8000

%define KERNEL_BASE 0x100000
%define BUFFER 0x10000          ; 64 KiB segment reused as VBE_MIRROR after loading
%define MAP 0x5000

dw 0xDADA
start:
    cli
    cld
    xor ax,ax
    mov ss,ax
    mov sp,0x7C00
    mov ds,ax
    mov es,ax
    mov [drive],dl
    sti

    ; Up to 128 enabled or disabled 24-byte E820 records, below VBE scratch.
    mov dword [MAP],0
    mov di,MAP+4
    xor ebx,ebx
.e820:
    mov eax,0xE820
    mov edx,0x534D4150
    mov ecx,24
    mov dword [es:di+20],1
    int 0x15
    jc .map_done
    cmp eax,0x534D4150
    jne bad_map
    cmp ecx,20
    jb bad_map
    cmp ecx,24
    jae .extended
    mov dword [es:di+20],1
.extended:
    inc dword [MAP]
    add di,24
    test ebx,ebx
    jz .map_done
    cmp dword [MAP],128
    jb .e820
    jmp bad_map
.map_done:
    mov cx,[MAP]
    jcxz .missing
    mov si,MAP+4
    xor di,di
.check:
    test byte [si+20],1
    jz .next
    cmp dword [si+4],0
    jne .next
    mov eax,[si]
    cmp eax,KERNEL_RAM_END
    jae .next
    mov edx,[si+8]
    or edx,[si+12]
    jz .next
    mov edx,eax
    add edx,[si+8]
    jc .large
    cmp dword [si+12],0
    je .end
.large:
    mov edx,0xFFFFFFFF
.end:
    cmp edx,KERNEL_BASE
    jbe .next
    cmp dword [si+16],1
    jne bad_map
    cmp eax,KERNEL_BASE
    ja .next
    cmp edx,KERNEL_RAM_END
    jb .next
    inc di
.next:
    add si,24
    loop .check
    test di,di
    jnz .a20
.missing:
    jmp bad_map
.a20:
    mov ax,0x2401
    int 0x15
    in al,0x92
    and al,0xFE
    or al,2
    out 0x92,al
    cli
    mov ax,0xFFFF
    mov es,ax
    mov al,[0x500]
    mov ah,[es:0x510]
    mov byte [0x500],0
    mov byte [es:0x510],0xFF
    cmp byte [0x500],0
    mov [es:0x510],ah
    mov [0x500],al
    sti
    jne bad_a20

    ; EDD transfers never cross a 64 KiB DMA boundary. Fall back to single
    ; sector CHS reads, also using the same low-memory bounce buffer.
    mov dl,[drive]
    mov bx,0x55AA
    mov ah,0x41
    int 0x13
    jc use_chs
    cmp bx,0xAA55
    jne use_chs
    test cx,1
    jz use_chs
    jmp read_chunk
use_chs:
    mov dl,[drive]
    mov ah,0x08
    int 0x13
    jc bad_disk
    mov al,cl
    and ax,63
    jz bad_disk
    mov [sectors],ax
    movzx ax,dh
    inc ax
    mov [heads],ax
read_chunk:
    mov ax,[remaining]
    test ax,ax
    jz loaded
    cmp word [sectors],0
    jne .chs
    cmp ax,64
    jbe .edd
    mov ax,64
.edd:
    mov [count],ax
    mov [dap_count],ax
    mov dl,[drive]
    mov si,dap
    mov ah,0x42
    int 0x13
    jc use_chs
    jmp .copy
.chs:
    mov word [count],1
    mov ax,[lba]
    xor dx,dx
    div word [sectors]
    mov cl,dl
    inc cl
    xor dx,dx
    div word [heads]
    mov dh,dl
    mov ch,al
    shl ah,6
    or cl,ah
    mov ax,BUFFER >> 4
    mov es,ax
    xor bx,bx
    mov dl,[drive]
    mov ax,0x0201
    int 0x13
    jc bad_disk
.copy:
    cli
    lgdt [gdtr]
    mov eax,cr0
    or eax,1
    mov cr0,eax
    jmp 0x08:copy_high

[BITS 32]
copy_high:
    mov ax,0x10
    mov ds,ax
    mov es,ax
    movzx ecx,word [count]
    sub [remaining],cx
    add [lba],ecx
    shl ecx,7
    mov esi,BUFFER
    mov edi,[destination]
    cld
    rep movsd
    mov [destination],edi
    jmp 0x18:back16

[BITS 16]
back16:
    mov ax,0x20
    mov ds,ax
    mov es,ax
    mov ss,ax
    mov eax,cr0
    and al,0xFE
    mov cr0,eax
    jmp 0:real_mode
real_mode:
    xor ax,ax
    mov ds,ax
    mov es,ax
    mov ss,ax
    sti
    jmp read_chunk

loaded:
    cld
%if VIDEO_WIDTH != 0
    call video_setup
%else
    mov dword [0x6000],0
%endif
    cli
    lgdt [gdtr]
    mov eax,cr0
    or eax,1
    mov cr0,eax
    jmp 0x08:protected

bad_map:
    mov si,map_error
    jmp error
bad_a20:
    mov si,a20_error
    jmp error
bad_disk:
    mov si,disk_error
error:
    cld
    xor bx,bx
.print:
    lodsb
    test al,al
    jz .halt
    mov ah,0x0E
    int 0x10
    jmp .print
.halt:
    cli
    hlt
    jmp .halt

align 8
gdt:
    dq 0,0x00CF9A000000FFFF,0x00CF92000000FFFF
    dq 0x00009A000000FFFF,0x000092000000FFFF
gdtr:
    dw gdtr-gdt-1
    dd gdt
align 4
dap:
    db 16,0
dap_count: dw 0
    dw 0,BUFFER >> 4
lba: dq 1+LOADER_SECTORS
destination: dd KERNEL_BASE
remaining: dw KERNEL_SECTORS
count: dw 0
sectors: dw 0
heads: dw 0
drive: db 0
map_error: db "No contiguous E820 RAM for kernel",0
a20_error: db "A20 unavailable",0
disk_error: db "Kernel disk read failed",0

[BITS 32]
protected:
    mov ax,0x10
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    mov ss,ax
    mov esp,0x90000
    jmp 0x08:KERNEL_BASE

[BITS 16]
%if VIDEO_WIDTH != 0
%include "boot/video.inc"
%endif
