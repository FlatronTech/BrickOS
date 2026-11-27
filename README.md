# BrickOS

A 32-bit x86 hobby operating system with a classic Windows-inspired desktop GUI, written in C, C++, and x86 assembly.

## Features

- **Boot & Kernel (`kernel/`)**: Multiboot kernel loaded at `0x100000` via GRUB 2.16, with IDT/PIC/PIT setup, PS/2 keyboard & mouse, IDE ATA PIO, and FAT12/FAT16 (VFAT LFN) filesystem support.
- **Graphics**: VESA/BGA and VMware SVGA-II framebuffer drivers with live resolution switching, window manager, taskbar, Start menu, desktop icons, drag & drop, and boot splash.
- **Apps (`userspace/apps/`)**: Explorer, Notepad, Paint, Terminal, Calculator, Control Panel, Task Manager, System Info, BMP Viewer, Run, and Setup/OOBE.

## Layout

- `boot/` — GRUB configuration
- `kernel/` — bootloader entry, core kernel, drivers, GUI & window manager
- `userspace/` — C++ desktop applications and `brick_api.hpp`
- `assets/`, `config/` — fonts and `.inf` configs packed into the ramdisk
- `tools/` — image builders (`mkramdisk`, `mkgrubdisk`, `mkgrubhdd`)

## Building

Requires `i686-w64-mingw32-gcc`, `i686-w64-mingw32-g++`, `nasm`, `ld`, `objcopy`, `xorriso`, `qemu-img`, and `make`.

```bash
make clean
make
```

Outputs `brickos.img` (floppy), `brickos_hdd.img` / `brickos_hdd.vmdk` (hard disk), and `brickos.iso` (CD-ROM).
