#include "kernel.h"
#include "string.h"
#include "../boot/multiboot.h"
#include "../drivers/drv_display.h"
#include "../drivers/drv_keyboard.h"
#include "../drivers/drv_mouse.h"
#include "../drivers/fat.h"
#include "../drivers/drv_ide.h"
#include "../gui/gui.h"
#include "../gui/wm.h"
#include "../gui/default_font.h"

#define VGA_MEMORY 0xB8000

/* Global framebuffer and font state */
u32 bi_fb = 0;
u16 bi_pitch = 0;
u8  bi_bpp = 0, bi_vesa = 0;
u32 bi_font = 0;
int fw = 800, fh = 600, fpitch = 0, fbpp = 0;
u8* fb = 0;
u8* backbuf = (u8*)0x300000;
u8* ramdisk = (u8*)0x800000;

/* Physical RAM */
u32 total_ram_mb = 0;
u32 total_ram_kb = 0;

/* ISO boot: extra GRUB modules carry install data */
u8*  install_kernel_data  = 0;
u32  install_kernel_size  = 0;
u8*  install_ramdisk_data = 0;
u32  install_ramdisk_size = 0;
int  iso_boot_mode        = 0;

struct LoadedFont font_storage;
struct LoadedFont* sys_font = &font_storage;
int font_loaded = 0;

struct LoadedFont term_font_storage;
struct LoadedFont* term_font = &term_font_storage;
int term_font_loaded = 0;

/* Interrupts & IDT */
struct idt_e { u16 lo; u16 sel; u8 zero; u8 type; u16 hi; } __attribute__((packed));
struct idt_e idt[48];
struct { u16 lim; u32 base; } __attribute__((packed)) idtr;

volatile u32 ticks = 0;
#define KBUF 256
volatile char kbuf[KBUF];
volatile int khead = 0, ktail = 0;
volatile int esc_pressed = 0;

/* Serial debugging (COM1: 0x3F8) */
void serial_init(void) {
    outb(0x3F8 + 1, 0x00);
    outb(0x3F8 + 3, 0x80);
    outb(0x3F8 + 0, 0x03); /* 38400 baud */
    outb(0x3F8 + 1, 0x00);
    outb(0x3F8 + 3, 0x03); /* 8 bits, no parity, 1 stop */
    outb(0x3F8 + 2, 0xC7); /* FIFO */
    outb(0x3F8 + 4, 0x0B);
}

void serial_putc(char c) {
    for (int i = 0; i < 10000; i++) {
        if (inb(0x3F8 + 5) & 0x20) break;
    }
    outb(0x3F8, (u8)c);
}

void serial_print(const char* s) {
    if (!s) return;
    while (*s) {
        if (*s == '\n') serial_putc('\r');
        serial_putc(*s++);
    }
}

void serial_print_hex(u32 val) {
    const char hex[] = "0123456789ABCDEF";
    serial_print("0x");
    for (int i = 28; i >= 0; i -= 4) {
        serial_putc(hex[(val >> i) & 0x0F]);
    }
}

void serial_print_dec(u32 val) {
    char buf[12];
    int idx = 0;
    if (val == 0) { serial_putc('0'); return; }
    while (val > 0) {
        buf[idx++] = '0' + (val % 10);
        val /= 10;
    }
    for (int i = idx - 1; i >= 0; i--) {
        serial_putc(buf[i]);
    }
}

void exc_handler(int v) {
    __asm__ volatile("cli");
    u8* m = (u8*)VGA_MEMORY;
    const char* h = "0123456789ABCDEF";
    m[0] = 'E'; m[1] = 0x4F; m[2] = 'X'; m[3] = 0x4F;
    m[4] = 'C'; m[5] = 0x4F; m[6] = ' '; m[7] = 0x4F;
    m[8] = h[(v >> 4) & 15]; m[9] = 0x4F;
    m[10] = h[v & 15]; m[11] = 0x4F;
    for (;;) __asm__ volatile("hlt");
}

#define EXC(n) void __attribute__((naked)) exc##n(void){__asm__ volatile("pushl $" #n "\n movl %0,%%eax\n call *%%eax\n"::"i"(exc_handler));}
EXC(0)EXC(1)EXC(2)EXC(3)EXC(4)EXC(5)EXC(6)EXC(7)
EXC(8)EXC(9)EXC(10)EXC(11)EXC(12)EXC(13)EXC(14)EXC(15)
EXC(16)EXC(17)EXC(18)EXC(19)EXC(20)EXC(21)EXC(22)EXC(23)
EXC(24)EXC(25)EXC(26)EXC(27)EXC(28)EXC(29)EXC(30)EXC(31)

static u32 exctab[32] = {
    (u32)(unsigned long)exc0,  (u32)(unsigned long)exc1,  (u32)(unsigned long)exc2,  (u32)(unsigned long)exc3,
    (u32)(unsigned long)exc4,  (u32)(unsigned long)exc5,  (u32)(unsigned long)exc6,  (u32)(unsigned long)exc7,
    (u32)(unsigned long)exc8,  (u32)(unsigned long)exc9,  (u32)(unsigned long)exc10, (u32)(unsigned long)exc11,
    (u32)(unsigned long)exc12, (u32)(unsigned long)exc13, (u32)(unsigned long)exc14, (u32)(unsigned long)exc15,
    (u32)(unsigned long)exc16, (u32)(unsigned long)exc17, (u32)(unsigned long)exc18, (u32)(unsigned long)exc19,
    (u32)(unsigned long)exc20, (u32)(unsigned long)exc21, (u32)(unsigned long)exc22, (u32)(unsigned long)exc23,
    (u32)(unsigned long)exc24, (u32)(unsigned long)exc25, (u32)(unsigned long)exc26, (u32)(unsigned long)exc27,
    (u32)(unsigned long)exc28, (u32)(unsigned long)exc29, (u32)(unsigned long)exc30, (u32)(unsigned long)exc31
};

void idt_set(int n, u32 addr) {
    u16 cs;
    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    idt[n].lo = addr & 0xFFFF;
    idt[n].sel = cs;
    idt[n].zero = 0;
    idt[n].type = 0x8E;
    idt[n].hi = addr >> 16;
}

void __attribute__((naked)) irq_ignore(void) {
    __asm__ volatile("push %eax\n mov $0x20,%al\n out %al,$0x20\n out %al,$0xA0\n pop %eax\n iret\n");
}

void early_idt(void) {
    for (int i = 0; i < 48; i++) {
        idt_set(i, (i < 32) ? exctab[i] : (u32)(unsigned long)irq_ignore);
    }
    idtr.lim = sizeof(idt) - 1;
    idtr.base = (u32)(unsigned long)idt;
    __asm__ volatile("lidt %0" :: "m"(idtr));
}

void tick_handler(void) { ticks++; }

static int shift_held = 0;
static int ctrl_held = 0;

static char sc2asc(int sc) {
    static const char lo[] = "1234567890-=";
    static const char hi[] = "!@#$%^&*()_+";

    if (sc == 0x2A || sc == 0x36) { shift_held = 1; return 0; }
    if (sc == 0x1D) { ctrl_held = 1; return 0; }
    if (sc == 0x1C) return '\n';
    if (sc == 0x0E) return '\b';
    if (sc == 0x39) return ' ';
    if (sc == 0x0F) return '\t';
    if (sc == 0x34) return shift_held ? '>' : '.';
    if (sc == 0x33) return shift_held ? '<' : ',';
    if (sc == 0x35) return shift_held ? '?' : '/';
    if (sc == 0x27) return shift_held ? ':' : ';';
    if (sc == 0x28) return shift_held ? '"' : '\'';

    if (sc >= 2 && sc <= 0x0D) return shift_held ? hi[sc - 2] : lo[sc - 2];
    if (sc >= 0x10 && sc <= 0x19) {
        char c = "qwertyuiop"[sc - 0x10];
        if (ctrl_held) return (char)(c - 'a' + 1);
        return shift_held ? c - 32 : c;
    }
    if (sc >= 0x1E && sc <= 0x26) {
        char c = "asdfghjkl"[sc - 0x1E];
        if (ctrl_held) return (char)(c - 'a' + 1);
        return shift_held ? c - 32 : c;
    }
    if (sc >= 0x2C && sc <= 0x32) {
        char c = "zxcvbnm"[sc - 0x2C];
        if (ctrl_held) return (char)(c - 'a' + 1);
        return shift_held ? c - 32 : c;
    }

    if (sc == 0x4A) return '-';
    if (sc == 0x4E) return '+';
    if (sc == 0x37) return '*';

    if (sc == 0x48) return KEY_UP;
    if (sc == 0x50) return KEY_DOWN;
    if (sc == 0x4B) return KEY_LEFT;
    if (sc == 0x4D) return KEY_RIGHT;
    if (sc == 0x47) return KEY_HOME;
    if (sc == 0x4F) return KEY_END;

    return 0;
}

void kbd_handler(void) {
    u8 sc = inb(0x60);
    serial_print("[KBD] scancode: ");
    serial_print_hex(sc);
    serial_print("\n");
    if (sc == 0xE0) return;
    if (sc & 0x80) {
        int s = sc & 0x7F;
        if (s == 0x2A || s == 0x36) shift_held = 0;
        if (s == 0x1D) ctrl_held = 0;
        return;
    }
    char c = sc2asc(sc);
    serial_print("[KBD] sc2asc: '");
    serial_putc(c ? c : '?');
    serial_print("'\n");
    if (c && ((khead + 1) & (KBUF - 1)) != ktail) {
        kbuf[khead] = c;
        khead = (khead + 1) & (KBUF - 1);
        serial_print("[KBD] buffered, head=");
        serial_print_dec(khead);
        serial_print(" tail=");
        serial_print_dec(ktail);
        serial_print("\n");
    }
    if (sc == 1) esc_pressed = 1;
}

void __attribute__((naked)) irq0_stub(void) {
    __asm__ volatile("pusha\n mov %0,%%eax\n call *%%eax\n mov $0x20,%%eax\n out %%al,$0x20\n popa\n iret\n" :: "i"(tick_handler));
}

void __attribute__((naked)) irq1_stub(void) {
    __asm__ volatile("pusha\n mov %0,%%eax\n call *%%eax\n mov $0x20,%%eax\n out %%al,$0x20\n popa\n iret\n" :: "i"(kbd_handler));
}

volatile int mouse_x = 320, mouse_y = 240, mouse_btn = 0;
static int mouse_cycle = 0;
static u8 mouse_bytes[3];
static u32 mouse_last_tick = 0;

void mouse_handler(void) {
    u8 status = inb(0x64);
    while (status & 1) {
        u8 data = inb(0x60);
        if (status & 0x20) {
            if (mouse_cycle != 0 && (ticks - mouse_last_tick > 5)) {
                mouse_cycle = 0;
            }
            mouse_last_tick = ticks;
            if (mouse_cycle == 0) {
                if ((data & 0xC8) == 0x08) {
                    mouse_bytes[0] = data;
                    mouse_cycle = 1;
                }
            } else if (mouse_cycle == 1) {
                mouse_bytes[1] = data;
                mouse_cycle = 2;
            } else {
                mouse_bytes[2] = data;
                mouse_cycle = 0;
                int rx = (int)mouse_bytes[1];
                int ry = (int)mouse_bytes[2];
                if (mouse_bytes[0] & 0x10) rx -= 256;
                if (mouse_bytes[0] & 0x20) ry -= 256;
                if (rx >= -100 && rx <= 100 && ry >= -100 && ry <= 100) {
                    mouse_x += rx;
                    mouse_y -= ry;
                    if (mouse_x < 0) mouse_x = 0;
                    if (mouse_x >= fw) mouse_x = fw - 1;
                    if (mouse_y < 0) mouse_y = 0;
                    if (mouse_y >= fh) mouse_y = fh - 1;
                    mouse_btn = mouse_bytes[0] & 0x07;
                    {
                        extern void serial_print(const char*);
                        serial_print("[MOUSE] pkt btn=");
                        serial_print_dec((u32)mouse_btn);
                        serial_print(" x=");
                        serial_print_dec((u32)mouse_x);
                        serial_print(" y=");
                        serial_print_dec((u32)mouse_y);
                        serial_print("\n");
                    }
                } else {
                    extern void serial_print(const char*);
                    serial_print("[MOUSE] rejected rx/ry\n");
                }
            }
        }
        status = inb(0x64);
    }
}

void __attribute__((naked)) irq12_stub(void) {
    __asm__ volatile("pusha\n mov %0,%%eax\n call *%%eax\n mov $0x20,%%al\n out %%al,$0xA0\n out %%al,$0x20\n popa\n iret\n" :: "i"(mouse_handler));
}

static void mouse_wait(u8 t) {
    u32 to = 100000;
    if (t == 0) {
        while (to--) { if (inb(0x64) & 1) return; }
    } else {
        while (to--) { if (!(inb(0x64) & 2)) return; }
    }
}

static void mouse_write(u8 v) {
    mouse_wait(1); outb(0x64, 0xD4);
    mouse_wait(1); outb(0x60, v);
}

static u8 mouse_read(void) {
    u32 to = 100000;
    while (to--) {
        u8 st = inb(0x64);
        if ((st & 0x21) == 0x21) return inb(0x60);
    }
    return 0;
}

static void mouse_init(void) {
    u32 to = 10000; while (to--) { if (inb(0x64) & 1) inb(0x60); }
    mouse_wait(1); outb(0x64, 0xA8);
    mouse_wait(1); outb(0x64, 0x20); mouse_wait(0); u8 s = inb(0x60);
    s |= 2; s &= ~0x20; s |= 1;
    mouse_wait(1); outb(0x64, 0x60); mouse_wait(1); outb(0x60, s);
    mouse_write(0xF6); mouse_read();
    mouse_write(0xF4); mouse_read();
    to = 10000; while (to--) { if (inb(0x64) & 1) inb(0x60); }
    mouse_cycle = 0; mouse_btn = 0;
    mouse_x = fw / 2; mouse_y = fh / 2;
}

void interrupts_init(void) {
    outb(0x20, 0x11); outb(0xA0, 0x11);
    outb(0x21, 0x20); outb(0xA1, 0x28);
    outb(0x21, 0x04); outb(0xA1, 0x02);
    outb(0x21, 0x01); outb(0xA1, 0x01);

    idt_set(32, (u32)(unsigned long)irq0_stub);
    idt_set(33, (u32)(unsigned long)irq1_stub);
    idt_set(44, (u32)(unsigned long)irq12_stub);

    outb(0x43, 0x36);
    outb(0x40, 11932 & 0xFF);
    outb(0x40, 11932 >> 8);

    mouse_init();
    outb(0x21, ~((1 << 0) | (1 << 1) | (1 << 2)));
    outb(0xA1, ~(1 << 4));

    __asm__ volatile("sti");
}

char kbd_get(void) {
    while (khead == ktail) __asm__ volatile("hlt");
    char c = kbuf[ktail];
    ktail = (ktail + 1) & (KBUF - 1);
    return c;
}

char kbd_try(void) {
    if (khead == ktail) return 0;
    char c = kbuf[ktail];
    ktail = (ktail + 1) & (KBUF - 1);
    serial_print("[KBD] kbd_try popped: '");
    if (c == '\n') serial_print("\\n");
    else if (c == '\r') serial_print("\\r");
    else serial_putc(c);
    serial_print("'\n");
    return c;
}

void cpuid(u32 ax, u32* a, u32* b, u32* c, u32* d) {
    __asm__ volatile("push %%ebx\ncpuid\nmov %%ebx,%%esi\npop %%ebx"
                     : "=a"(*a), "=S"(*b), "=c"(*c), "=d"(*d)
                     : "a"(ax));
}

void get_cpu_brand(char* out, int max_len) {
    u32 max_ext, b, c, d;
    cpuid(0x80000000, &max_ext, &b, &c, &d);
    if (max_ext >= 0x80000004) {
        char raw[49];
        u32* p = (u32*)raw;
        cpuid(0x80000002, &p[0], &p[1], &p[2], &p[3]);
        cpuid(0x80000003, &p[4], &p[5], &p[6], &p[7]);
        cpuid(0x80000004, &p[8], &p[9], &p[10], &p[11]);
        raw[48] = 0;
        char* s = raw;
        while (*s == ' ') s++;
        int i = 0;
        while (s[i] && i < max_len - 1) { out[i] = s[i]; i++; }
        out[i] = 0;
    } else {
        u32 a;
        cpuid(0, &a, &b, &d, &c);
        char ven[13];
        *(u32*)&ven[0] = b; *(u32*)&ven[4] = c; *(u32*)&ven[8] = d; ven[12] = 0;
        int i = 0;
        while (ven[i] && i < max_len - 1) { out[i] = ven[i]; i++; }
        out[i] = 0;
    }
}

static u8 cmos_read(u8 reg) {
    outb(0x70, reg);
    return inb(0x71);
}

static u8 bcd2bin(u8 val) {
    return ((val >> 4) * 10) + (val & 0x0F);
}

void get_rtc_time(char* out) {
    while (cmos_read(0x0A) & 0x80) {}
    u8 s = cmos_read(0x00);
    u8 m = cmos_read(0x02);
    u8 h = cmos_read(0x04);
    u8 reg_b = cmos_read(0x0B);
    if (!(reg_b & 0x04)) {
        s = bcd2bin(s);
        m = bcd2bin(m);
        h = ((h & 0x7F) >> 4) * 10 + (h & 0x0F);
    }
    if (!(reg_b & 0x02) && (cmos_read(0x04) & 0x80)) {
        h = (h + 12) % 24;
    }
    out[0] = '0' + (h / 10);
    out[1] = '0' + (h % 10);
    out[2] = ':';
    out[3] = '0' + (m / 10);
    out[4] = '0' + (m % 10);
    out[5] = ':';
    out[6] = '0' + (s / 10);
    out[7] = '0' + (s % 10);
    out[8] = 0;
}

static u32 acpi_find_rsdp(void) {
    /* Search EBDA (first 1 KB) */
    u32 ebda = (u32)(*(u16*)0x40E) << 4;
    if (ebda >= 0x80000 && ebda < 0xA0000) {
        for (u32 addr = ebda; addr < ebda + 1024; addr += 16) {
            const char* p = (const char*)addr;
            if (p[0]=='R' && p[1]=='S' && p[2]=='D' && p[3]==' ' &&
                p[4]=='P' && p[5]=='T' && p[6]=='R' && p[7]==' ')
                return addr;
        }
    }
    /* Search BIOS ROM area 0xE0000 .. 0xFFFFF */
    for (u32 addr = 0xE0000; addr < 0x100000; addr += 16) {
        const char* p = (const char*)addr;
        if (p[0]=='R' && p[1]=='S' && p[2]=='D' && p[3]==' ' &&
            p[4]=='P' && p[5]=='T' && p[6]=='R' && p[7]==' ')
            return addr;
    }
    return 0;
}

static void acpi_poweroff(void) {
    u32 rsdp_addr = acpi_find_rsdp();
    if (!rsdp_addr) return;

    u32 rsdt_addr = *(u32*)(rsdp_addr + 16);
    if (!rsdt_addr || rsdt_addr >= 0x40000000) return;

    const char* rsdt = (const char*)rsdt_addr;
    if (rsdt[0]!='R' || rsdt[1]!='S' || rsdt[2]!='D' || rsdt[3]!='T') return;

    u32 rsdt_len = *(u32*)(rsdt_addr + 4);
    if (rsdt_len < 36 || rsdt_len > 65536) return;
    u32 entries = (rsdt_len - 36) / 4;

    u32 fadt_addr = 0;
    for (u32 i = 0; i < entries; i++) {
        u32 tbl = *(u32*)(rsdt_addr + 36 + i * 4);
        if (!tbl || tbl >= 0x40000000) continue;
        const char* sig = (const char*)tbl;
        if (sig[0]=='F' && sig[1]=='A' && sig[2]=='C' && sig[3]=='P') {
            fadt_addr = tbl;
            break;
        }
    }
    if (!fadt_addr) return;

    u32 dsdt_addr    = *(u32*)(fadt_addr + 40);
    u32 smi_cmd      = *(u32*)(fadt_addr + 48);
    u8  acpi_enable  = *(u8* )(fadt_addr + 52);
    u32 pm1a_cnt     = *(u32*)(fadt_addr + 64);
    u32 pm1b_cnt     = *(u32*)(fadt_addr + 68);

    if (!pm1a_cnt) return;

    /* Enable ACPI mode if not already active */
    if (smi_cmd && acpi_enable && !(inw((u16)pm1a_cnt) & 1)) {
        outb((u16)smi_cmd, acpi_enable);
        for (volatile int t = 0; t < 1000000; t++) {
            if (inw((u16)pm1a_cnt) & 1) break;
        }
    }

    /* Parse _S5_ sleep type values from DSDT AML */
    u16 slp_typa = 0, slp_typb = 0;
    int found_s5 = 0;
    if (dsdt_addr && dsdt_addr < 0x40000000) {
        const u8* dsdt = (const u8*)dsdt_addr;
        if (dsdt[0]=='D' && dsdt[1]=='S' && dsdt[2]=='D' && dsdt[3]=='T') {
            u32 dsdt_len = *(u32*)(dsdt_addr + 4);
            if (dsdt_len > 36 && dsdt_len < 0x200000) {
                for (u32 i = 36; i + 10 < dsdt_len; i++) {
                    if (dsdt[i]=='_' && dsdt[i+1]=='S' && dsdt[i+2]=='5' && dsdt[i+3]=='_') {
                        /* Check AML NameOp (0x08) before _S5_ or Scope/Name */
                        if (i > 0 && dsdt[i-1] != 0x08 && !(i > 1 && dsdt[i-2] == 0x08)) continue;
                        u32 p = i + 4;
                        if (dsdt[p] == 0x12) { /* PackageOp */
                            p++;
                            u8 pkg_lead = dsdt[p++];
                            p += (pkg_lead >> 6); /* skip extra PkgLength bytes */
                            p++; /* skip NumElements */
                            if (dsdt[p] == 0x0A) { p++; slp_typa = dsdt[p++]; }
                            else if (dsdt[p] == 0x00) { p++; slp_typa = 0; }
                            else if (dsdt[p] == 0x01) { p++; slp_typa = 1; }
                            if (dsdt[p] == 0x0A) { p++; slp_typb = dsdt[p++]; }
                            else if (dsdt[p] == 0x00) { p++; slp_typb = 0; }
                            else if (dsdt[p] == 0x01) { p++; slp_typb = 1; }
                            found_s5 = 1;
                            break;
                        }
                    }
                }
            }
        }
    }

    if (found_s5) {
        outw((u16)pm1a_cnt, (u16)((slp_typa << 10) | (1 << 13)));
        if (pm1b_cnt) outw((u16)pm1b_cnt, (u16)((slp_typb << 10) | (1 << 13)));
    }
}

void system_shutdown(void) {
    __asm__ volatile("cli");

    /* 1. Standard ACPI S5 power off (works on QEMU, VMware, VirtualBox, real HW) */
    acpi_poweroff();

    /* 2. Emulator-specific fallbacks */
    outw(0x604,  0x2000); /* QEMU PIIX4 / Q35 */
    outw(0xB004, 0x2000); /* Bochs / older QEMU */
    outw(0x4004, 0x3400); /* VirtualBox */
    outw(0x1004, 0x3C00); /* VMware ACPI PM1a fallback */

    /* 3. If hardware did not power off immediately, blank screen cleanly and halt */
    gui_reset_clip();
    gui_rect(0, 0, fw, fh, 0x000000);
    gui_flip();

    for (;;) {
        __asm__ volatile("hlt");
    }
}

void vesa_live_switch(u16 mode) {
    int target_w = 800, target_h = 600;
    if (mode == VESA_640x480) { target_w = 640; target_h = 480; }
    else if (mode == 0x4118 || mode == 0x118) { target_w = 1024; target_h = 768; }
    else if (mode == 0x4143 || mode == 0x143) { target_w = 1280; target_h = 960; }
    drv_display_set_resolution(target_w, target_h);
}

/* Multiboot Main Entry Point */
extern u32 __bss_start, __bss_end;

void kernel_main(u32 magic, multiboot_info_t* mbi) {
    /* 1. Clear BSS */
    u32* bss = &__bss_start;
    while (bss < &__bss_end) *bss++ = 0;

    /* Initialize builtin font */
    my_memcpy(&font_storage, &builtin_font, sizeof(struct LoadedFont));
    sys_font = &font_storage;
    font_loaded = 1;

    /* 2. Setup IDT early */
    early_idt();
    serial_init();
    serial_print("[BrickOS] Kernel booted, serial logging initialized.\n");

    /* 3. Parse Multiboot1 information */
    if (magic == MULTIBOOT_BOOTLOADER_MAGIC && mbi) {
        /* Parse real physical RAM */
        if ((mbi->flags & MULTIBOOT_INFO_MEM_MAP) && mbi->mmap_length > 0 && mbi->mmap_addr) {
            u8* p = (u8*)mbi->mmap_addr;
            u8* end = p + mbi->mmap_length;
            u32 max_kb = 0;
            while (p < end) {
                u32 sz = *(u32*)p;
                if (sz < 20) break;
                u32 base_lo = *(u32*)(p + 4);
                u32 base_hi = *(u32*)(p + 8);
                u32 len_lo  = *(u32*)(p + 12);
                u32 len_hi  = *(u32*)(p + 16);
                u32 type    = *(u32*)(p + 20);
                if (type == 1 && base_hi == 0) {
                    u32 top_kb = (base_lo + len_lo) / 1024;
                    if (top_kb > max_kb) max_kb = top_kb;
                }
                p += (sz + 4);
            }
            if (max_kb > 0) {
                total_ram_kb = max_kb;
                total_ram_mb = (max_kb + 512) / 1024;
            }
        }
        if (total_ram_mb == 0 && (mbi->flags & MULTIBOOT_INFO_MEMORY)) {
            total_ram_kb = 1024 + mbi->mem_upper;
            total_ram_mb = (total_ram_kb + 512) / 1024;
        }

        if (mbi->flags & MULTIBOOT_INFO_FRAMEBUFFER_INFO) {
            bi_fb    = (u32)mbi->framebuffer_addr;
            bi_pitch = (u16)mbi->framebuffer_pitch;
            fw       = (int)mbi->framebuffer_width;
            fh       = (int)mbi->framebuffer_height;
            bi_bpp   = mbi->framebuffer_bpp;
            bi_vesa  = 1;
        }

        if ((mbi->flags & MULTIBOOT_INFO_MODS) && mbi->mods_count > 0 && mbi->mods_addr) {
            multiboot_module_t* mod = (multiboot_module_t*)mbi->mods_addr;
            ramdisk = (u8*)mod->mod_start;

            /* ISO boot: modules[1] = kernel.elf copy, modules[2] = ramdisk copy */
            if (mbi->mods_count >= 2) {
                multiboot_module_t* m1 = (multiboot_module_t*)mbi->mods_addr + 1;
                install_kernel_data = (u8*)m1->mod_start;
                install_kernel_size = m1->mod_end - m1->mod_start;
            }
            if (mbi->mods_count >= 3) {
                multiboot_module_t* m2 = (multiboot_module_t*)mbi->mods_addr + 2;
                install_ramdisk_data = (u8*)m2->mod_start;
                install_ramdisk_size = m2->mod_end - m2->mod_start;
            }
            if (mbi->mods_count >= 2) iso_boot_mode = 1;

            /* Ensure backbuf does not overlap any Multiboot module */
            u32 max_mod_end = 0;
            for (u32 mi = 0; mi < mbi->mods_count; mi++) {
                multiboot_module_t* mm = (multiboot_module_t*)mbi->mods_addr + mi;
                if (mm->mod_end > max_mod_end) max_mod_end = mm->mod_end;
            }
            if (max_mod_end > 0x300000) {
                backbuf = (u8*)((max_mod_end + 0xFFF) & ~0xFFF);
            }
        }
    }

    /* Fallback for RAM detection if not set by Multiboot */
    if (total_ram_mb == 0) {
        u32 cnt = *(u32*)0x71C;
        if (cnt > 0 && cnt <= 32) {
            u32 tkb = 0;
            for (u32 i = 0; i < cnt; i++) {
                u8* e = (u8*)(0x720 + i * 20);
                u32 ty = e[16] | (e[17] << 8) | (e[18] << 16) | (e[19] << 24);
                if (ty == 1) {
                    u32 ll = e[8] | (e[9] << 8) | (e[10] << 16) | (e[11] << 24);
                    tkb += ll / 1024;
                }
            }
            if (tkb > 0) {
                total_ram_kb = tkb;
                total_ram_mb = (tkb + 512) / 1024;
            }
        }
    }
    if (total_ram_mb == 0) {
        total_ram_mb = 128;
        total_ram_kb = 128 * 1024;
    }
    serial_print("[BrickOS] Detected physical RAM: ");
    serial_print_dec(total_ram_mb);
    serial_print(" MB (");
    serial_print_dec(total_ram_kb);
    serial_print(" KB)\n");

    /* 4. Display initialization fallback if not set by multiboot */
    drv_display_init();
    if (!bi_fb) {
        bi_fb    = drv_display_get_fb_base();
        fw       = drv_display_get_width();
        fh       = drv_display_get_height();
        bi_pitch = (u16)drv_display_get_pitch();
        bi_bpp   = (u8)drv_display_get_bpp();
    }

    if (fw <= 0) fw = 800;
    if (fh <= 0) fh = 600;
    fpitch = bi_pitch ? bi_pitch : fw * 4;
    fbpp   = bi_bpp ? bi_bpp : 32;
    fb     = (u8*)(unsigned long)bi_fb;

    /* 5. Initialize Interrupts and Drivers */
    interrupts_init();
    fat_init();
    ide_init();

    /* 6. Load font from ramdisk */
    if (fat_read_file("FONT.BIN", (u8*)sys_font, sizeof(struct LoadedFont)) > 0) {
        font_loaded = 1;
    }
    if (fat_read_file("TERM.BIN", (u8*)term_font, sizeof(struct LoadedFont)) > 0) {
        term_font_loaded = 1;
    }

    /* 7. Run GUI Desktop */
    boot_anim();
    run_gui();

    for (;;) {
        __asm__ volatile("hlt");
    }
}
