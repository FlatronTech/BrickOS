#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/*
 * Creates a raw bootable disk image with GRUB i386-pc.
 *
 * Layout:
 *   Sector 0:       GRUB boot.img (MBR), patched with sector of core.img (LBA 1)
 *   Sector 1:       GRUB diskboot.img, patched with blocklist pointing to remaining sectors of core
 *   Sector 2..N:    Remainder of GRUB core.img (standalone or with embedded memdisk)
 */

int main(int argc, char** argv) {
    const char* boot_path = "grub-2.16/i386-pc/boot.img";
    const char* standalone_path = "standalone.img";
    const char* out_path = (argc > 1) ? argv[1] : "brickos.img";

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

    /* Total sectors for core: (core_size + 511) / 512 */
    unsigned int core_sectors = (core_size + 511) / 512;
    unsigned int remaining_sectors = (core_sectors > 1) ? (core_sectors - 1) : 0;

    /*
     * 1. Patch boot.img:
     *    boot.img loads sector 1 (LBA 1) into memory.
     *    In grub i386-pc boot.S:
     *    Offset 0x5C (8 bytes): 64-bit first sector of kernel (LBA) -> 1
     *    Offset 0x64 (1 byte): boot drive (0xFF = keep BIOS DL drive)
     */
    uint64_t first_lba = 1;
    memcpy(&boot[0x5C], &first_lba, sizeof(first_lba));
    boot[0x64] = 0xFF;

    /*
     * Add MBR partition entry at 0x1BE (Partition 1)
     */
    boot[0x1BE] = 0x80; /* Active / Bootable */
    boot[0x1BF] = 0x00; /* Start Head 0 */
    boot[0x1C0] = 0x02; /* Start Sector 2, Cyl 0 */
    boot[0x1C1] = 0x00; /* Start Cyl 0 */
    boot[0x1C2] = 0x0C; /* FAT32 LBA */
    boot[0x1C3] = 0x01; /* End Head 1 */
    boot[0x1C4] = 0x12; /* End Sector 18 */
    boot[0x1C5] = 0x4F; /* End Cyl 79 */

    uint32_t part_lba = 1;
    uint32_t part_sectors = 2879;
    memcpy(&boot[0x1C6], &part_lba, 4);
    memcpy(&boot[0x1CA], &part_sectors, 4);

    boot[0x1FE] = 0x55;
    boot[0x1FF] = 0xAA;

    /*
     * 2. Patch diskboot.img (the first sector of core):
     *    In diskboot.S:
     *    Blocklist structure starts at 0x1F4:
     *      0x1F4 (8 bytes, uint64_t): 64-bit LBA start of remaining sectors -> 2
     *      0x1FC (2 bytes, uint16_t): number of sectors to read -> remaining_sectors
     *      0x1FE (2 bytes, uint16_t): segment to load next -> 0x0820
     */
    uint64_t core_start_lba = 2;
    uint16_t core_rem = (uint16_t)remaining_sectors;
    uint16_t core_seg = 0x0820;

    memcpy(&core[0x1F4], &core_start_lba, sizeof(core_start_lba));
    memcpy(&core[0x1FC], &core_rem, sizeof(core_rem));
    memcpy(&core[0x1FE], &core_seg, sizeof(core_seg));

    /* Output full raw disk image padded to 1.44MB or standard size */
    size_t total_img_size = (1 + core_sectors) * 512;
    if (total_img_size < 1474560) total_img_size = 1474560; // standard 1.44MB floppy size

    unsigned char* disk = calloc(1, total_img_size);
    memcpy(disk, boot, 512);
    memcpy(disk + 512, core, core_size);

    FILE* fo = fopen(out_path, "wb");
    if (!fo) { printf("Error writing %s\n", out_path); return 1; }
    fwrite(disk, 1, total_img_size, fo);
    fclose(fo);

    printf("Successfully built GRUB bootable disk: %s (%u core sectors, total %u bytes)\n",
           out_path, core_sectors, (unsigned int)total_img_size);

    free(core);
    free(disk);
    return 0;
}
