; 16-bit BIOS setup, DS = ES = 0. Leave the loader's mode 3 intact if
; there is no matching VBE direct-color mode. See drivers/video/video.c.
%ifndef VIDEO_WIDTH
    %define VIDEO_WIDTH 1024
%endif
%if VIDEO_WIDTH = 1024
    %define VIDEO_HEIGHT 768
%elif VIDEO_WIDTH = 800
    %define VIDEO_HEIGHT 600
%elif VIDEO_WIDTH != 0
    %error VIDEO_WIDTH must be 1024, 800 or 0
%endif

VIDEO_BOOT equ 0x6000          ; magic, width, height, pitch, mode, physical
VBE_INFO   equ 0x6010          ; 512 bytes
VBE_MODE   equ 0x6210          ; 256 bytes
VIDEO_FONT equ 0x6400          ; 128 x 16 bytes, through 0x6bff

video_setup:
    mov dword [VIDEO_BOOT],0
%if VIDEO_WIDTH
    pushf
    pushad
    push ds
    push es
    push fs
    push gs

    ; Keep the firmware's 8x16 ASCII glyphs before leaving text mode.
    mov ax,0x1130
    mov bh,6
    int 0x10
    push es
    pop ds
    mov si,bp
    xor ax,ax
    mov es,ax
    mov di,VIDEO_FONT
    mov cx,1024
    cld
    rep movsw
    mov ds,ax

    mov di,VBE_INFO
    mov dword [di],'VBE2'
    mov ax,0x4f00
    call .bios
    jne .done
    cmp dword [VBE_INFO],'VESA'
    jne .done
    cmp word [VBE_INFO+4],0x0200
    jb .done
    cmp dword [VBE_INFO+14],0
    je .done
    lfs si,[VBE_INFO+14]       ; far pointer, possibly into VBE_INFO itself
    mov bp,512                 ; bound even an unterminated firmware list
.next:
    dec bp
    js .done
    mov cx,[fs:si]
    add si,2
    jc .done
    cmp cx,0xffff
    je .done
    mov [VIDEO_BOOT+10],cx
    mov di,VBE_MODE
    mov ax,0x4f01
    call .bios
    jne .next
    mov ax,[VBE_MODE]
    and ax,0x99                ; supported, color, graphics, linear framebuffer
    cmp ax,0x99
    jne .next
    cmp word [VBE_MODE+18],VIDEO_WIDTH
    jne .next
    cmp word [VBE_MODE+20],VIDEO_HEIGHT
    jne .next
    cmp word [VBE_MODE+24],0x2001  ; one plane, 32 bits per pixel
    jne .next
    cmp byte [VBE_MODE+27],6       ; direct color
    jne .next
    mov ax,[VBE_MODE+16]
    mov di,VBE_MODE+31
    cmp word [VBE_INFO+4],0x0300
    jb .layout
    mov ax,[VBE_MODE+50]       ; VBE 3 has separate linear pitch and masks
    mov di,VBE_MODE+54
.layout:
    cmp dword [di],0x08081008  ; red 8@16, green 8@8
    jne .next
    cmp word [di+4],0x0008     ; blue 8@0
    jne .next
    cmp ax,VIDEO_WIDTH*4
    jb .next
    cmp ax,4096
    ja .next
    test ax,3
    jnz .next
    mov [VIDEO_BOOT+8],ax

    ; Place scanout 64 rows into VRAM. This leaves more than 128 KiB for
    ; the legacy A0000 and B8000 apertures without aliasing visible pixels.
    movzx eax,ax
    imul edx,eax,VIDEO_HEIGHT+64
    movzx ebx,word [VBE_INFO+18]
    shl ebx,16
    cmp edx,ebx
    ja .next
    mov ebx,[VBE_MODE+40]
    cmp ebx,0x400000           ; same lower bound as vm_map_framebuffer
    jb .next
    add edx,ebx
    jc .next
    shl eax,6
    add eax,ebx
    mov [VIDEO_BOOT+12],eax

    mov bx,[VIDEO_BOOT+10]
    or bx,0x4000
    mov ax,0x4f02
    call .bios
    jne .restore
    xor bx,bx
    xor cx,cx
    mov dx,64
    mov ax,0x4f07
    call .bios
    jne .restore

    ; std VGA exposes only the A0000 bank while VBE is enabled. Confirm it
    ; can hold the indexed frame (and the text mirror if B8000 is absent).
    mov ax,0xa000
    mov es,ax
    mov word [es:0],0x0720
    cmp word [es:0],0x0720
    jne .restore
    mov word [VIDEO_BOOT+4],VIDEO_WIDTH
    mov word [VIDEO_BOOT+6],VIDEO_HEIGHT
    mov dword [VIDEO_BOOT],'VBE1'
    jmp .done

.restore:
    mov ax,3
    int 0x10
.done:
    pop gs
    pop fs
    pop es
    pop ds
    popad
    popf
    ret

.bios:
    push ds
    push es
    push fs
    push si
    push bp
    int 0x10
    pop bp
    pop si
    pop fs
    pop es
    pop ds
    cmp ax,0x004f
%endif
    ret
