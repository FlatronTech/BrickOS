[bits 32]

MB_MAGIC    equ 0x1BADB002
MB_FLAGS    equ 0x00000007   ; PAGE_ALIGN (1) | MEMORY_INFO (2) | VIDEO_MODE (4)
MB_CHECKSUM equ -(MB_MAGIC + MB_FLAGS)

section .multiboot
align 4
    dd MB_MAGIC
    dd MB_FLAGS
    dd MB_CHECKSUM
    dd 0, 0, 0, 0, 0         ; a.out / ELF kludge unneeded
    dd 0                     ; mode_type: 0 = linear framebuffer
    dd 800                   ; width
    dd 600                   ; height
    dd 32                    ; depth

section .text
global _start
extern _kernel_main

_start:
    cli
    mov esp, stack_top
    ; Enable x87 FPU: clear EM (bit 2) and TS (bit 3), set MP (bit 1) and NE (bit 5)
    mov ecx, cr0
    and ecx, ~0x0C
    or  ecx, 0x22
    mov cr0, ecx
    fninit
    push ebx                 ; Multiboot info structure pointer
    push eax                 ; Multiboot magic
    call _kernel_main

.halt:
    cli
    hlt
    jmp .halt

section .stack nobits
align 16
stack_bottom:
    resb 65536               ; 64 KB stack
stack_top:
