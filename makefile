# BrickOS Makefile
# Architecture: GRUB Bootloader + C Kernel + C++ Userspace

CC = i686-w64-mingw32-gcc
CXX = i686-w64-mingw32-g++
LD = ld
AS = nasm
OBJCOPY = C:/msys64/mingw64/bin/objcopy.exe

CFLAGS = -ffreestanding -fno-builtin -fno-stack-protector -nostdlib -mno-sse -mno-sse2 -mno-mmx -O2
CXXFLAGS = -ffreestanding -fno-builtin -fno-stack-protector -nostdlib -fno-exceptions -fno-rtti -fno-use-cxa-atexit -mno-sse -mno-sse2 -mno-mmx -O2

KERNEL_OBJS = kernel/boot/entry.o \
              kernel/core/kernel.o \
              kernel/core/string.o \
              kernel/gui/gui.o \
              kernel/gui/wm.o \
              kernel/drivers/fat.o \
              kernel/drivers/drv_keyboard.o \
              kernel/drivers/drv_mouse.o \
              kernel/drivers/drv_display.o \
              kernel/drivers/drv_ide.o

USERSPACE_OBJS = userspace/apps/app_bmpview.o \
                 userspace/apps/app_calc.o \
                 userspace/apps/app_ctrlpanel.o \
                 userspace/apps/app_explorer.o \
                 userspace/apps/app_fileprops.o \
                 userspace/apps/app_notepad.o \
                 userspace/apps/app_paint.o \
                 userspace/apps/app_saveas.o \
                 userspace/apps/app_sysinfo.o \
                 userspace/apps/app_taskmgr.o \
                 userspace/apps/app_terminal.o \
                 userspace/apps/app_welcome.o \
                 userspace/apps/app_brickver.o \
                 userspace/apps/app_run.o \
                 userspace/apps/app_setup.o

ALL_OBJS = $(KERNEL_OBJS) $(USERSPACE_OBJS)

QEMU_IMG := C:/msys64/mingw64/bin/qemu-img.exe
XORRISO  := C:/msys64/usr/bin/xorriso.exe

all: brickos.img brickos_hdd.img brickos_hdd.vmdk brickos.iso

kernel/boot/entry.o: kernel/boot/entry.asm
	$(AS) -f elf32 $< -o $@

kernel/core/%.o: kernel/core/%.c
	$(CC) $(CFLAGS) -c $< -o $@

kernel/gui/%.o: kernel/gui/%.c
	$(CC) $(CFLAGS) -c $< -o $@

kernel/drivers/%.o: kernel/drivers/%.c
	$(CC) $(CFLAGS) -c $< -o $@

userspace/apps/%.o: userspace/apps/%.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

tools/mkramdisk.exe: tools/mkramdisk.c
	$(CC) -O2 $< -o $@

tools/mkgrubdisk.exe: tools/mkgrubdisk.c
	$(CC) -O2 $< -o $@

tools/mkgrubhdd.exe: tools/mkgrubhdd.c
	$(CC) -O2 $< -o $@

ramdisk.img: tools/mkramdisk.exe config/mouse.inf config/keyboard.inf config/monitor.inf config/display.inf assets/FONT.BIN assets/TERM.BIN
	./tools/mkramdisk.exe $@

kernel.pe: $(ALL_OBJS) kernel/linker.ld
	$(LD) -m i386pe -e _start --image-base 0x100000 --section-alignment 0x1000 --file-alignment 0x1000 -T kernel/linker.ld -o $@ $(ALL_OBJS)

kernel.elf: kernel.pe
	$(OBJCOPY) -I pei-i386 -O elf32-i386 --change-section-vma .text=0x100000 --change-section-lma .text=0x100000 --set-start 0x100030 $< $@

standalone.img: kernel.elf ramdisk.img boot/grub/grub.cfg
	./grub-2.16/grub-mkstandalone.exe -d ./grub-2.16/i386-pc -O i386-pc -C none \
		--install-modules="biosdisk part_msdos fat normal multiboot configfile all_video vbe vga video video_bochs video_cirrus search search_fs_file test echo" \
		--fonts="" --themes="" --locales="" -o $@ \
		"boot/grub/grub.cfg=boot/grub/grub.cfg" \
		"boot/kernel.elf=kernel.elf" \
		"boot/ramdisk.img=ramdisk.img"

brickos.img: standalone.img tools/mkgrubdisk.exe
	./tools/mkgrubdisk.exe $@

brickos_hdd.img: standalone.img tools/mkgrubhdd.exe
	./tools/mkgrubhdd.exe $@

brickos_hdd.vmdk: brickos_hdd.img
	$(QEMU_IMG) convert -f raw -O vmdk brickos_hdd.img brickos_hdd.vmdk

brickos.iso: kernel.elf ramdisk.img boot/grub/grub_iso.cfg grub_embedded.cfg
	@mkdir -p iso_root/boot/grub/i386-pc
	cp kernel.elf  iso_root/boot/kernel.elf
	cp ramdisk.img iso_root/boot/ramdisk.img
	cp boot/grub/grub_iso.cfg iso_root/boot/grub/grub.cfg
	./grub-2.16/grub-mkimage.exe -d ./grub-2.16/i386-pc -O i386-pc \
		-p /boot/grub --config=grub_embedded.cfg \
		-o iso_root/boot/grub/i386-pc/core.img \
		biosdisk iso9660 search search_fs_file part_msdos fat normal multiboot \
		configfile all_video vbe vga video video_bochs video_cirrus test echo
	cp ./grub-2.16/i386-pc/cdboot.img iso_root/boot/grub/i386-pc/cdboot.img
	cat ./grub-2.16/i386-pc/cdboot.img iso_root/boot/grub/i386-pc/core.img > iso_root/boot/grub/i386-pc/eltorito.img
	-$(XORRISO) -as mkisofs -R -J -joliet-long \
		-b boot/grub/i386-pc/eltorito.img \
		-no-emul-boot -boot-load-size 4 -boot-info-table \
		--grub2-boot-info --grub2-mbr ./grub-2.16/i386-pc/boot.img \
		-o brickos.iso iso_root

clean:
	rm -f kernel/boot/*.o kernel/core/*.o kernel/gui/*.o kernel/drivers/*.o
	rm -f userspace/apps/*.o
	rm -f tools/*.exe
	rm -f kernel.pe kernel.elf ramdisk.img standalone.img brickos.img brickos_hdd.img brickos_hdd.vmdk brickos.iso
	rm -rf iso_root grub_core_cd.img brickos_eltorito_boot.img brickos_eltorito.img

.PHONY: all clean
