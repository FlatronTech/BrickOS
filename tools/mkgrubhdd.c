#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/*
 * Creates a bootable 64MB MBR Hard Drive image with GRUB i386-pc
 * and a complete FAT32 system partition with all operating system files.
 *
 * Layout:
 *   Sector 0:          MBR with GRUB boot.img + Partition Table (Partition 1 starts at LBA 2048)
 *   Sector 1..2047:    Post-MBR gap containing GRUB core.img (diskboot.img + core)
 *   Sector 2048..N:    FAT32 system partition:
 *                      /README.TXT
 *                      /SYSTEM.INF
 *                      /BOOT/KERNEL.ELF
 *                      /BOOT/RAMDISK.IMG
 *                      /BOOT/GRUB/GRUB.CFG
 */

#define HDD_TOTAL_SECTORS 131072 /* 64 MB */
#define PART1_START_LBA   2048
#define PART1_SECTORS     (HDD_TOTAL_SECTORS - PART1_START_LBA)

static unsigned char* read_file(const char* path, size_t* size_out) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char* buf = malloc(sz);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, sz, f) != (size_t)sz) { free(buf); fclose(f); return NULL; }
    fclose(f);
    if (size_out) *size_out = (size_t)sz;
    return buf;
}

static void set_fat(unsigned char* part_buf, uint32_t reserved, uint32_t fat_size, uint32_t c, uint32_t val) {
    val &= 0x0FFFFFFF;
    uint32_t o1 = reserved * 512 + c * 4;
    uint32_t o2 = (reserved + fat_size) * 512 + c * 4;
    memcpy(part_buf + o1, &val, 4);
    memcpy(part_buf + o2, &val, 4);
}

static void make_dir_entry(unsigned char* dest, const char* name11, uint8_t attr, uint32_t clust, uint32_t sz) {
    memset(dest, 0, 32);
    memcpy(dest, name11, 11);
    dest[11] = attr;
    uint16_t chi = (uint16_t)((clust >> 16) & 0xFFFF);
    uint16_t clo = (uint16_t)(clust & 0xFFFF);
    memcpy(dest + 20, &chi, 2);
    memcpy(dest + 26, &clo, 2);
    memcpy(dest + 28, &sz, 4);
}

static void build_fat32_partition(unsigned char* part_buf, uint32_t start_lba, uint32_t total_sec) {
    uint32_t reserved = 32;
    uint32_t data_sec = total_sec - reserved;
    uint32_t clusters = data_sec / 8;
    uint32_t fat_size = (clusters * 4 + 511) / 512;
    if (fat_size < 32) fat_size = 32;
    uint32_t data_start = reserved + 2 * fat_size;

    /* 1. VBR at sector 0 */
    uint8_t* vbr = part_buf;
    memset(vbr, 0, 512);
    vbr[0] = 0xEB; vbr[1] = 0x58; vbr[2] = 0x90;
    memcpy(&vbr[3], "MSWIN4.1", 8);
    *(uint16_t*)&vbr[11] = 512;       /* Bytes per sector */
    vbr[13] = 8;                      /* Sectors per cluster (4KB) */
    *(uint16_t*)&vbr[14] = (uint16_t)reserved;
    vbr[16] = 2;                      /* Number of FATs */
    vbr[21] = 0xF8;                   /* Media descriptor (fixed disk) */
    *(uint16_t*)&vbr[24] = 63;        /* Sectors per track */
    *(uint16_t*)&vbr[26] = 255;       /* Heads */
    *(uint32_t*)&vbr[28] = start_lba; /* Hidden sectors */
    *(uint32_t*)&vbr[32] = total_sec; /* Total sectors */
    *(uint32_t*)&vbr[36] = fat_size;  /* Sectors per FAT */
    *(uint32_t*)&vbr[44] = 2;         /* Root cluster */
    *(uint16_t*)&vbr[48] = 1;         /* FSInfo sector */
    *(uint16_t*)&vbr[50] = 6;         /* Backup boot sector */
    vbr[64] = 0x80;                   /* BIOS drive */
    vbr[66] = 0x29;                   /* Extended boot signature */
    *(uint32_t*)&vbr[67] = 0x19842026;/* Volume ID */
    memcpy(&vbr[71], "BRICKOS_SYS", 11);
    memcpy(&vbr[82], "FAT32   ", 8);
    vbr[510] = 0x55; vbr[511] = 0xAA;

    /* Backup VBR at sector 6 */
    memcpy(part_buf + 6 * 512, vbr, 512);

    /* 2. FSInfo at sector 1 and sector 7 */
    uint8_t* fsinfo = part_buf + 512;
    memset(fsinfo, 0, 512);
    *(uint32_t*)&fsinfo[0]   = 0x41615252;
    *(uint32_t*)&fsinfo[484] = 0x61417272;
    *(uint32_t*)&fsinfo[488] = clusters - 75;
    *(uint32_t*)&fsinfo[492] = 75;
    fsinfo[510] = 0x55; fsinfo[511] = 0xAA;
    memcpy(part_buf + 7 * 512, fsinfo, 512);

    /* 3. Base FAT entries */
    set_fat(part_buf, reserved, fat_size, 0, 0x0FFFFFF8);
    set_fat(part_buf, reserved, fat_size, 1, 0x0FFFFFFF);
    set_fat(part_buf, reserved, fat_size, 2, 0x0FFFFFFF); /* Root dir */
    set_fat(part_buf, reserved, fat_size, 3, 0x0FFFFFFF); /* README.TXT */
    set_fat(part_buf, reserved, fat_size, 4, 0x0FFFFFFF); /* SYSTEM.INF */
    set_fat(part_buf, reserved, fat_size, 5, 0x0FFFFFFF); /* BOOT dir */
    set_fat(part_buf, reserved, fat_size, 6, 0x0FFFFFFF); /* BOOT/GRUB dir */
    set_fat(part_buf, reserved, fat_size, 7, 0x0FFFFFFF); /* GRUB.CFG */

    #define CLUST_OFF(c) ((size_t)(data_start + ((c) - 2) * 8) * 512)

    /* Cluster 2: Root Directory */
    uint8_t* rdir = part_buf + CLUST_OFF(2);
    memset(rdir, 0, 4096);
    make_dir_entry(rdir + 0,   "BRICKOS_SYS", 0x08, 0, 0);

    const char* readme = "BrickOS 2.0 (C) 2026 Flatronix\r\n\r\n"
                         "Installed operating system files:\r\n"
                         "  /BOOT/KERNEL.ELF    - BrickOS 32-bit Multiboot Kernel\r\n"
                         "  /BOOT/RAMDISK.IMG   - System Resources, Fonts & Drivers\r\n"
                         "  /BOOT/GRUB/GRUB.CFG - GRUB Bootloader Configuration\r\n"
                         "  /SYSTEM.INF         - System Environment Information\r\n";
    uint32_t readme_sz = (uint32_t)strlen(readme);
    make_dir_entry(rdir + 32,  "README  TXT", 0x20, 3, readme_sz);

    const char* sysinf = "[BrickOS]\r\nVersion=2.0\r\nBuild=2026\r\nUser=Flatronix\r\nComputer=BRICK-PC\r\nFileSystem=FAT32\r\n";
    uint32_t sysinf_sz = (uint32_t)strlen(sysinf);
    make_dir_entry(rdir + 64,  "SYSTEM  INF", 0x20, 4, sysinf_sz);

    make_dir_entry(rdir + 96,  "BOOT       ", 0x10, 5, 0);

    /* Cluster 3: README.TXT */
    uint8_t* c3 = part_buf + CLUST_OFF(3);
    memset(c3, 0, 4096);
    memcpy(c3, readme, readme_sz);

    /* Cluster 4: SYSTEM.INF */
    uint8_t* c4 = part_buf + CLUST_OFF(4);
    memset(c4, 0, 4096);
    memcpy(c4, sysinf, sysinf_sz);

    /* Cluster 5: /BOOT Directory */
    uint8_t* bdir = part_buf + CLUST_OFF(5);
    memset(bdir, 0, 4096);
    make_dir_entry(bdir + 0,  ".          ", 0x10, 5, 0);
    make_dir_entry(bdir + 32, "..         ", 0x10, 0, 0);
    make_dir_entry(bdir + 64, "GRUB       ", 0x10, 6, 0);

    /* Read and inject kernel.elf (clusters 8..38) */
    size_t k_sz = 0;
    unsigned char* k_data = read_file("kernel.elf", &k_sz);
    if (k_data) {
        uint32_t k_clusts = ((uint32_t)k_sz + 4095) / 4096;
        for (uint32_t i = 0; i < k_clusts; i++) {
            uint32_t c = 8 + i;
            uint32_t nxt = (i == k_clusts - 1) ? 0x0FFFFFFF : (c + 1);
            set_fat(part_buf, reserved, fat_size, c, nxt);
        }
        memcpy(part_buf + CLUST_OFF(8), k_data, k_sz);
        make_dir_entry(bdir + 96, "KERNEL  ELF", 0x20, 8, (uint32_t)k_sz);
        printf("  Injected /BOOT/KERNEL.ELF (%u bytes, %u clusters)\n", (unsigned int)k_sz, k_clusts);
        free(k_data);
    }

    /* Read and inject ramdisk.img (clusters 39..74) */
    size_t r_sz = 0;
    unsigned char* r_data = read_file("ramdisk.img", &r_sz);
    if (r_data) {
        uint32_t r_clusts = ((uint32_t)r_sz + 4095) / 4096;
        for (uint32_t i = 0; i < r_clusts; i++) {
            uint32_t c = 39 + i;
            uint32_t nxt = (i == r_clusts - 1) ? 0x0FFFFFFF : (c + 1);
            set_fat(part_buf, reserved, fat_size, c, nxt);
        }
        memcpy(part_buf + CLUST_OFF(39), r_data, r_sz);
        make_dir_entry(bdir + 128, "RAMDISK IMG", 0x20, 39, (uint32_t)r_sz);
        printf("  Injected /BOOT/RAMDISK.IMG (%u bytes, %u clusters)\n", (unsigned int)r_sz, r_clusts);
        free(r_data);
    }

    /* Cluster 6: /BOOT/GRUB Directory */
    uint8_t* gdir = part_buf + CLUST_OFF(6);
    memset(gdir, 0, 4096);
    make_dir_entry(gdir + 0,  ".          ", 0x10, 6, 0);
    make_dir_entry(gdir + 32, "..         ", 0x10, 5, 0);

    /* Read and inject /BOOT/GRUB/GRUB.CFG (cluster 7) */
    size_t g_sz = 0;
    unsigned char* g_data = read_file("boot/grub/grub.cfg", &g_sz);
    if (g_data) {
        memcpy(part_buf + CLUST_OFF(7), g_data, g_sz);
        make_dir_entry(gdir + 64, "GRUB    CFG", 0x20, 7, (uint32_t)g_sz);
        printf("  Injected /BOOT/GRUB/GRUB.CFG (%u bytes)\n", (unsigned int)g_sz);
        free(g_data);
    }
}

int main(int argc, char** argv) {
    const char* boot_path = "grub-2.16/i386-pc/boot.img";
    const char* standalone_path = "standalone.img";
    const char* out_path = (argc > 1) ? argv[1] : "brickos_hdd.img";

    FILE* fb = fopen(boot_path, "rb");
    if (!fb) { printf("Error opening %s\n", boot_path); return 1; }
    unsigned char boot[512];
    if (fread(boot, 1, 512, fb) != 512) { printf("Error reading boot.img\n"); fclose(fb); return 1; }
    fclose(fb);

    FILE* fs = fopen(standalone_path, "rb");
    if (!fs) { printf("Error opening %s\n", standalone_path); return 1; }
    fseek(fs, 0, SEEK_END);
    long core_size = ftell(fs);
    fseek(fs, 0, SEEK_SET);

    unsigned char* core = malloc(core_size);
    if (fread(core, 1, core_size, fs) != (size_t)core_size) {
        printf("Error reading standalone.img\n");
        fclose(fs);
        free(core);
        return 1;
    }
    fclose(fs);

    unsigned int core_sectors = (core_size + 511) / 512;
    unsigned int remaining_sectors = (core_sectors > 1) ? (core_sectors - 1) : 0;

    /*
     * 1. Patch boot.img for Hard Disk MBR:
     *    LBA of first sector of core = 1
     *    Boot drive = 0xFF (use BIOS drive passed in DL, e.g. 0x80)
     */
    uint64_t first_lba = 1;
    memcpy(&boot[0x5C], &first_lba, sizeof(first_lba));
    boot[0x64] = 0xFF;

    /*
     * 2. Add standard MBR Partition 1 at 0x1BE:
     *    Active bootable = 0x80
     *    Type = 0x0C (FAT32 LBA)
     *    Start LBA = 2048:  C=0, H=32, S=33 (for 255 heads, 63 spt)
     *    End LBA = 131071:  C=8, H=40, S=32
     */
    /* Clear NT signature and all 4 partition entries (70 bytes at 0x1B8..0x1FD) */
    memset(&boot[0x1B8], 0, 70);
    uint32_t disk_sig = 0x19842026;
    memcpy(&boot[0x1B8], &disk_sig, 4);

    boot[0x1BE] = 0x80; /* Bootable */
    boot[0x1BF] = 32;   /* Start Head 32 */
    boot[0x1C0] = 33;   /* Start Sector 33 (1-based), Cyl high 0 */
    boot[0x1C1] = 0;    /* Start Cyl 0 */
    boot[0x1C2] = 0x0C; /* FAT32 LBA */
    boot[0x1C3] = 40;   /* End Head 40 */
    boot[0x1C4] = 32;   /* End Sector 32 */
    boot[0x1C5] = 8;    /* End Cyl 8 */

    uint32_t part_start = PART1_START_LBA;
    uint32_t part_count = PART1_SECTORS;
    memcpy(&boot[0x1C6], &part_start, 4);
    memcpy(&boot[0x1CA], &part_count, 4);

    boot[0x1FE] = 0x55;
    boot[0x1FF] = 0xAA;

    /*
     * 3. Patch diskboot.img (first sector of core):
     *    0x1F4: uint64_t start LBA = 2
     *    0x1FC: uint16_t sector count = remaining_sectors
     *    0x1FE: uint16_t segment = 0x0820
     */
    uint64_t core_start_lba = 2;
    uint16_t core_rem = (uint16_t)remaining_sectors;
    uint16_t core_seg = 0x0820;

    memcpy(&core[0x1F4], &core_start_lba, sizeof(core_start_lba));
    memcpy(&core[0x1FC], &core_rem, sizeof(core_rem));
    memcpy(&core[0x1FE], &core_seg, sizeof(core_seg));

    /*
     * 4. Allocate 64MB disk image buffer and write sectors:
     */
    size_t total_bytes = (size_t)HDD_TOTAL_SECTORS * 512;
    unsigned char* hdd = calloc(1, total_bytes);
    if (!hdd) {
        printf("Error allocating HDD buffer\n");
        free(core);
        return 1;
    }

    /* Sector 0: MBR */
    memcpy(hdd, boot, 512);

    /* Sectors 1..N: core.img in post-MBR gap */
    memcpy(hdd + 512, core, core_size);

    /* Sector 2047: BrickOS persistent config (OOBE complete, Flatronix / BRICK-PC) */
    unsigned char* cfg_sec = hdd + (size_t)2047 * 512;
    uint32_t magic1 = 0x42724F53UL; /* "BrOS" */
    uint32_t magic2 = 0x43666721UL; /* "Cfg!" */
    uint32_t oobe = 1;
    uint32_t col = 0x008080; /* Teal desktop */
    memcpy(cfg_sec + 0, &magic1, 4);
    memcpy(cfg_sec + 4, &magic2, 4);
    memcpy(cfg_sec + 8, &oobe, 4);
    memcpy(cfg_sec + 12, &col, 4);
    memcpy(cfg_sec + 16, "Flatronix", 10);
    memcpy(cfg_sec + 48, "BRICK-PC", 9);

    /* Format Partition 1 (LBA 2048..N) as genuine FAT32 with all OS files */
    build_fat32_partition(hdd + (size_t)PART1_START_LBA * 512, PART1_START_LBA, PART1_SECTORS);

    /* Write out the HDD image file */
    FILE* fo = fopen(out_path, "wb");
    if (!fo) { printf("Error writing %s\n", out_path); free(hdd); free(core); return 1; }
    fwrite(hdd, 1, total_bytes, fo);
    fclose(fo);

    printf("Successfully built bootable Hard Drive image: %s (64 MB, %u sectors, %u core sectors)\n",
           out_path, (unsigned int)HDD_TOTAL_SECTORS, core_sectors);

    free(core);
    free(hdd);
    return 0;
}
