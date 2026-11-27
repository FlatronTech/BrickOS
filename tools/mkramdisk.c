#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TOTAL_SECTORS 1200
unsigned char img[TOTAL_SECTORS * 512];
unsigned char* fat = img + 1 * 512;
unsigned char* root = img + 19 * 512;
unsigned char* data = img + 33 * 512;
int next_cluster = 2;

void fat_set(int e, int v) {
    int i = e + e / 2;
    int w = fat[i] | (fat[i + 1] << 8);
    if (e & 1) w = (w & 0x000F) | (v << 4);
    else w = (w & 0xF000) | v;
    fat[i] = w & 0xFF; fat[i + 1] = w >> 8;
}

void make_name(const char* in, char* out) {
    int i;
    for (i = 0; i < 11; i++) out[i] = ' ';
    for (i = 0; in[i] && in[i] != '.' && i < 8; i++) out[i] = in[i];
    const char* d = strchr(in, '.');
    if (d) for (i = 0; d[1 + i] && i < 3; i++) out[8 + i] = d[1 + i];
}

int add_dir_in(unsigned char* dir_sec, int max_ent, const char* name, int parent_cl) {
    int slot = -1, i;
    for (i = 0; i < max_ent; i++) {
        if (dir_sec[i * 32] == 0 || (unsigned char)dir_sec[i * 32] == 0xE5) { slot = i; break; }
    }
    if (slot < 0) return -1;
    unsigned char* e = dir_sec + slot * 32;
    make_name(name, (char*)e);
    e[11] = 0x10;
    int cl = next_cluster++;
    fat_set(cl, 0xFFF);
    unsigned char* nd = data + (cl - 2) * 512;
    memset(nd, 0, 512);
    /* '.' */
    memset(nd, ' ', 11); nd[0] = '.'; nd[11] = 0x10;
    nd[26] = cl & 0xFF; nd[27] = cl >> 8;
    /* '..' */
    memset(nd + 32, ' ', 11); nd[32] = '.'; nd[33] = '.'; nd[32 + 11] = 0x10;
    nd[32 + 26] = parent_cl & 0xFF; nd[32 + 27] = parent_cl >> 8;

    e[26] = cl & 0xFF; e[27] = cl >> 8;
    e[28] = 0; e[29] = 0; e[30] = 0; e[31] = 0;
    return cl;
}

int add_file_in(unsigned char* dir_sec, int max_ent, const char* name, const unsigned char* buf, int size) {
    int slot = -1, i;
    for (i = 0; i < max_ent; i++) {
        if (dir_sec[i * 32] == 0 || (unsigned char)dir_sec[i * 32] == 0xE5) { slot = i; break; }
    }
    if (slot < 0) return -1;
    unsigned char* e = dir_sec + slot * 32;
    make_name(name, (char*)e);
    e[11] = 0x20;
    int clusters = (size + 511) / 512;
    if (clusters == 0) clusters = 1;
    int first = next_cluster;
    for (i = 0; i < clusters; i++) {
        int n = size - i * 512;
        if (n > 512) n = 512;
        if (n > 0) memcpy(data + (next_cluster - 2) * 512, buf + i * 512, n);
        fat_set(next_cluster, (i == clusters - 1) ? 0xFFF : next_cluster + 1);
        next_cluster++;
    }
    e[26] = first & 0xFF; e[27] = first >> 8;
    e[28] = size & 0xFF; e[29] = (size >> 8) & 0xFF; e[30] = (size >> 16) & 0xFF; e[31] = (size >> 24) & 0xFF;
    return first;
}

unsigned char* load_file(const char* p, int* sz) {
    FILE* f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); *sz = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char* b = malloc(*sz);
    fread(b, 1, *sz, f); fclose(f);
    return b;
}

int main(int argc, char** argv) {
    const char* out_name = (argc > 1) ? argv[1] : "ramdisk.img";
    memset(img, 0, sizeof(img));

    /* Initialize FAT12 Boot Sector params */
    img[0] = 0xEB; img[1] = 0x3C; img[2] = 0x90;
    memcpy(img + 3, "MSWIN4.1", 8);
    img[11] = 0x00; img[12] = 0x02; /* 512 bytes per sector */
    img[13] = 1;                    /* 1 sector per cluster */
    img[14] = 1; img[15] = 0;       /* 1 reserved sector */
    img[16] = 2;                    /* 2 FATs */
    img[17] = 224; img[18] = 0;     /* 224 root entries */
    img[19] = (TOTAL_SECTORS & 0xFF);
    img[20] = (TOTAL_SECTORS >> 8); /* 288 total sectors = 144 KB */
    img[21] = 0xF0;                 /* Media descriptor */
    img[22] = 9; img[23] = 0;       /* 9 sectors per FAT */
    img[24] = 18; img[25] = 0;      /* 18 sectors per track */
    img[26] = 2; img[27] = 0;       /* 2 heads */
    img[38] = 0x29;                 /* Extended boot signature */
    memcpy(img + 43, "BRICKOS    ", 11);
    memcpy(img + 54, "FAT12   ", 8);

    fat_set(0, 0xFF0);
    fat_set(1, 0xFFF);

    int sys_cl = add_dir_in(root, 224, "BRICKOS", 0);
    unsigned char* sys_dir = data + (sys_cl - 2) * 512;
    int drv_cl = add_dir_in(sys_dir, 16, "DRIVERS", sys_cl);
    unsigned char* drv_dir = data + (drv_cl - 2) * 512;
    int fnt_cl = add_dir_in(sys_dir, 16, "FONTS", sys_cl);
    unsigned char* fnt_dir = data + (fnt_cl - 2) * 512;
    add_dir_in(root, 224, "USR", 0);

    const char* readme = "Commands: help ls cat meminfo sysinfo time clear about reboot shutdown\r\n";
    add_file_in(sys_dir, 16, "README.TXT", (unsigned char*)readme, strlen(readme));
    const char* hello = "Hello from BrickOS 2.0!\r\n";
    add_file_in(sys_dir, 16, "HELLO.TXT", (unsigned char*)hello, strlen(hello));

    int sz = 0;
    unsigned char* d;
    if ((d = load_file("config/mouse.inf", &sz)))    { add_file_in(drv_dir, 16, "MOUSE.INF", d, sz); free(d); }
    if ((d = load_file("config/keyboard.inf", &sz))) { add_file_in(drv_dir, 16, "KEYBOARD.INF", d, sz); free(d); }
    if ((d = load_file("config/monitor.inf", &sz)))  { add_file_in(drv_dir, 16, "MONITOR.INF", d, sz); free(d); }
    if ((d = load_file("config/display.inf", &sz)))  { add_file_in(drv_dir, 16, "DISPLAY.INF", d, sz); free(d); }
    if ((d = load_file("assets/FONT.BIN", &sz)))     { add_file_in(fnt_dir, 16, "FONT.BIN", d, sz); free(d); }
    if ((d = load_file("assets/TERM.BIN", &sz)))     { add_file_in(fnt_dir, 16, "TERM.BIN", d, sz); free(d); }
    if ((d = load_file("assets/BRICK.BMP", &sz)))    { add_file_in(sys_dir, 16, "BRICK.BMP", d, sz); free(d); }

    FILE* f = fopen(out_name, "wb");
    if (!f) { printf("Cannot write %s\n", out_name); return 1; }
    fwrite(img, 1, sizeof(img), f);
    fclose(f);
    printf("%s created successfully (FAT12, 1.44MB)\n", out_name);
    return 0;
}
