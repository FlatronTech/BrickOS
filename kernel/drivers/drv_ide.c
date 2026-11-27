#include "drv_ide.h"
#include "../core/string.h"
#include "grub_boot_img.h"
#include "grub_core_hdd_img.h"

/* ATA I/O Ports */
#define ATA_PRIMARY_IO      0x1F0
#define ATA_PRIMARY_CTRL    0x3F6
#define ATA_SECONDARY_IO    0x170
#define ATA_SECONDARY_CTRL  0x376

/* ATA Register Offsets */
#define ATA_REG_DATA        0
#define ATA_REG_ERROR       1
#define ATA_REG_FEATURES    1
#define ATA_REG_SECCOUNT    2
#define ATA_REG_LBA_LO      3
#define ATA_REG_LBA_MID     4
#define ATA_REG_LBA_HI      5
#define ATA_REG_DRIVE_HEAD  6
#define ATA_REG_STATUS      7
#define ATA_REG_COMMAND     7

/* Status register bits */
#define ATA_SR_ERR  0x01
#define ATA_SR_DRQ  0x08
#define ATA_SR_DF   0x20
#define ATA_SR_RDY  0x40
#define ATA_SR_BSY  0x80

/* Commands */
#define ATA_CMD_READ_PIO    0x20
#define ATA_CMD_WRITE_PIO   0x30
#define ATA_CMD_CACHE_FLUSH 0xE7
#define ATA_CMD_IDENTIFY    0xEC

static struct IdeDrive ide_drives[IDE_MAX_DRIVES];
static int ide_count = 0;
u32 ide_sectors_read = 0;
u32 ide_sectors_written = 0;

/* Short 400ns delay by reading alternate status register 4 times */
static void ide_delay_400ns(u16 ctrl_base) {
    inb(ctrl_base);
    inb(ctrl_base);
    inb(ctrl_base);
    inb(ctrl_base);
}

/* Wait until BSY clears */
static int ide_wait_not_busy(u16 io_base) {
    for (int i = 0; i < 500000; i++) {
        u8 status = inb(io_base + ATA_REG_STATUS);
        if (!(status & ATA_SR_BSY)) return 0;
    }
    return -1; /* Timeout */
}

/* Wait until DRQ is set and BSY is clear.
 * NOTE: We do NOT abort on ATA_SR_DF (drive fault) because VMware's ATA
 * emulation may assert DF transiently during write operations.
 * We only abort on ERR or timeout. */
static int ide_wait_drq(u16 io_base) {
    for (int i = 0; i < 1000000; i++) {
        u8 status = inb(io_base + ATA_REG_STATUS);
        if (status & ATA_SR_ERR) return -1;
        /* Do NOT check ATA_SR_DF here â€” VMware sets it transiently */
        if (!(status & ATA_SR_BSY) && (status & ATA_SR_DRQ)) return 0;
    }
    return -1; /* Timeout */
}

/* Wait until BSY=0 AND DRDY=1 (required after drive select on VMware) */
static int ide_wait_drdy(u16 io_base) {
    for (int i = 0; i < 1000000; i++) {
        u8 status = inb(io_base + ATA_REG_STATUS);
        if (!(status & ATA_SR_BSY) && (status & ATA_SR_RDY)) return 0;
    }
    return -1; /* Timeout */
}

static void ide_identify_drive(int bus, int slave, int slot) {
    u16 io = (bus == 0) ? ATA_PRIMARY_IO : ATA_SECONDARY_IO;
    u16 ctrl = (bus == 0) ? ATA_PRIMARY_CTRL : ATA_SECONDARY_CTRL;

    ide_drives[slot].present = 0;
    ide_drives[slot].bus = bus;
    ide_drives[slot].slave = slave;
    ide_drives[slot].total_sectors = 0;
    ide_drives[slot].size_mb = 0;
    ide_drives[slot].model[0] = 0;

    /* Disable interrupts on this controller */
    outb(ctrl, 0x02);

    /* Select target drive: Master=0xA0, Slave=0xB0 */
    outb(io + ATA_REG_DRIVE_HEAD, 0xA0 | (slave << 4));
    ide_delay_400ns(ctrl);

    /* Clear sector count and LBA registers */
    outb(io + ATA_REG_SECCOUNT, 0);
    outb(io + ATA_REG_LBA_LO, 0);
    outb(io + ATA_REG_LBA_MID, 0);
    outb(io + ATA_REG_LBA_HI, 0);

    /* Send IDENTIFY command */
    outb(io + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);
    ide_delay_400ns(ctrl);

    /* If status is 0, drive does not exist */
    u8 status = inb(io + ATA_REG_STATUS);
    if (status == 0 || status == 0xFF) return;

    /* Poll until BSY clears */
    if (ide_wait_not_busy(io) != 0) return;

    /* Check if this is ATAPI or SATA rather than ATA */
    u8 mid = inb(io + ATA_REG_LBA_MID);
    u8 hi = inb(io + ATA_REG_LBA_HI);
    int is_atapi = 0;
    if ((mid == 0x14 && hi == 0xEB) || (mid == 0x69 && hi == 0x96)) {
        is_atapi = 1;
        /* Send IDENTIFY PACKET command (0xA1) */
        outb(io + ATA_REG_COMMAND, 0xA1);
        ide_delay_400ns(ctrl);
        if (ide_wait_not_busy(io) != 0) return;
        if (ide_wait_drq(io) != 0) return;
    } else {
        /* Wait for DRQ to be ready for ATA */
        if (ide_wait_drq(io) != 0) return;
    }

    /* Read 256 words of IDENTIFY data */
    u16 id_buf[256];
    for (int i = 0; i < 256; i++) {
        id_buf[i] = inw(io + ATA_REG_DATA);
    }

    /* Parse model string (words 27 to 46, 40 bytes) */
    char model[42];
    int mi = 0;
    for (int i = 27; i <= 46; i++) {
        model[mi++] = (char)(id_buf[i] >> 8);
        model[mi++] = (char)(id_buf[i] & 0xFF);
    }
    model[40] = 0;

    /* Trim trailing spaces */
    int len = 39;
    while (len >= 0 && (model[len] == ' ' || model[len] == 0)) {
        model[len--] = 0;
    }

    u32 sectors = 0;
    if (is_atapi) {
        sectors = 358400; /* ~700 MB standard CD */
        if (!model[0]) my_strcpy(model, "ATAPI CD-ROM");
    } else {
        /* Total LBA28 sectors (words 60 and 61) */
        sectors = ((u32)id_buf[61] << 16) | (u32)id_buf[60];
        if (sectors == 0) {
            /* Fallback: CHS sectors */
            u32 cyls = id_buf[1];
            u32 heads = id_buf[3];
            u32 spt = id_buf[6];
            sectors = cyls * heads * spt;
        }
    }

    ide_drives[slot].present = 1;
    ide_drives[slot].bus = bus;
    ide_drives[slot].slave = slave;
    ide_drives[slot].is_cdrom = is_atapi;
    ide_drives[slot].total_sectors = sectors;
    ide_drives[slot].size_mb = is_atapi ? 700 : (sectors / 2048); /* 512 bytes * 2048 sectors = 1MB */
    my_strcpy(ide_drives[slot].model, model);

    ide_count++;

    serial_print("[IDE] Detected Drive ");
    serial_print_dec(slot);
    serial_print(": ");
    serial_print(model);
    if (is_atapi) {
        serial_print(" [ATAPI CD-ROM]\n");
    } else {
        serial_print(" (");
        serial_print_dec(ide_drives[slot].size_mb);
        serial_print(" MB)\n");
    }
}

void ide_init(void) {
    ide_count = 0;
    for (int i = 0; i < IDE_MAX_DRIVES; i++) {
        ide_drives[i].present = 0;
    }

    serial_print("[IDE] Scanning IDE buses...\n");

    /* Scan Primary Master (0), Primary Slave (1), Secondary Master (2), Secondary Slave (3) */
    ide_identify_drive(0, 0, 0);
    ide_identify_drive(0, 1, 1);
    ide_identify_drive(1, 0, 2);
    ide_identify_drive(1, 1, 3);

    serial_print("[IDE] Total IDE drives found: ");
    serial_print_dec(ide_count);
    serial_print("\n");
}

int ide_get_drive_count(void) {
    return ide_count;
}

struct IdeDrive* ide_get_drive(int index) {
    if (index < 0 || index >= IDE_MAX_DRIVES) return 0;
    return &ide_drives[index];
}

int ide_has_cdrom(void) {
    extern int iso_boot_mode;
    if (iso_boot_mode) return 1;
    for (int i = 0; i < IDE_MAX_DRIVES; i++) {
        if (ide_drives[i].present && ide_drives[i].is_cdrom) return 1;
    }
    return 0;
}

struct IdeDrive* ide_get_cdrom_drive(void) {
    for (int i = 0; i < IDE_MAX_DRIVES; i++) {
        if (ide_drives[i].present && ide_drives[i].is_cdrom) return &ide_drives[i];
    }
    return 0;
}

int ide_get_cdrom_drive_index(void) {
    for (int i = 0; i < IDE_MAX_DRIVES; i++) {
        if (ide_drives[i].present && ide_drives[i].is_cdrom) return i;
    }
    return -1;
}

/* Number of ATAPI CD-ROM drives attached to the VM. */
int ide_get_cdrom_count(void) {
    int n = 0;
    for (int i = 0; i < IDE_MAX_DRIVES; i++) {
        if (ide_drives[i].present && ide_drives[i].is_cdrom) n++;
    }
    return n;
}

/* Map ordinal CD number (0-based) to its ide_drives[] slot, or -1. */
int ide_get_cdrom_index(int n) {
    if (n < 0) return -1;
    int k = 0;
    for (int i = 0; i < IDE_MAX_DRIVES; i++) {
        if (ide_drives[i].present && ide_drives[i].is_cdrom) {
            if (k == n) return i;
            k++;
        }
    }
    return -1;
}

/* Single ATAPI READ(10) attempt. Returns 0 on success. */
static int atapi_read_once(struct IdeDrive* drv, u32 lba, u8* buffer) {
    u16 io = (drv->bus == 0) ? ATA_PRIMARY_IO : ATA_SECONDARY_IO;
    u16 ctrl = (drv->bus == 0) ? ATA_PRIMARY_CTRL : ATA_SECONDARY_CTRL;

    /* Consume stale status so a leftover ERR/DRQ from a previous command
     * (possibly issued to the *other* drive on the same channel) is gone. */
    (void)inb(io + ATA_REG_STATUS);
    ide_delay_400ns(ctrl);

    if (ide_wait_not_busy(io) != 0) return -1;

    /* Select device (0xA0 master / 0xB0 slave) */
    outb(io + ATA_REG_DRIVE_HEAD, 0xA0 | (drv->slave << 4));
    ide_delay_400ns(ctrl);
    ide_delay_400ns(ctrl);
    /* Best effort: the device must be ready before it accepts PACKET.
     * Some ATAPI models are slow to assert DRDY, so a timeout is not fatal. */
    (void)ide_wait_drdy(io);

    /* Byte count limit: 2048 bytes (standard ISO 9660 sector), PIO mode */
    outb(io + ATA_REG_FEATURES, 0);
    outb(io + ATA_REG_SECCOUNT, 0);
    outb(io + ATA_REG_LBA_LO, 0);
    outb(io + ATA_REG_LBA_MID, 2048 & 0xFF);
    outb(io + ATA_REG_LBA_HI, (2048 >> 8) & 0xFF);

    /* Send PACKET command (0xA0) */
    outb(io + ATA_REG_COMMAND, 0xA0);
    ide_delay_400ns(ctrl);

    if (ide_wait_not_busy(io) != 0) return -1;
    if (ide_wait_drq(io) != 0) return -1;

    /* 12-byte SCSI READ(10) command (0x28) */
    u8 cmd[12];
    my_memset(cmd, 0, 12);
    cmd[0] = 0x28;
    cmd[2] = (u8)((lba >> 24) & 0xFF);
    cmd[3] = (u8)((lba >> 16) & 0xFF);
    cmd[4] = (u8)((lba >> 8) & 0xFF);
    cmd[5] = (u8)(lba & 0xFF);
    cmd[8] = 1; /* 1 sector */

    /* Write 6 words (little-endian packing of the big-endian CDB) */
    u16* cmd16 = (u16*)cmd;
    for (int i = 0; i < 6; i++) {
        outw(io + ATA_REG_DATA, cmd16[i]);
    }

    /* Wait for data */
    ide_delay_400ns(ctrl);
    if (ide_wait_not_busy(io) != 0) return -1;
    if (ide_wait_drq(io) != 0) return -1;

    /* Read 2048 bytes (1024 words) */
    u16* buf16 = (u16*)buffer;
    for (int i = 0; i < 1024; i++) {
        buf16[i] = inw(io + ATA_REG_DATA);
    }

    /* Command complete: wait for BSY clear, then read status to clear DRQ/IRQ */
    ide_delay_400ns(ctrl);
    (void)ide_wait_not_busy(io);
    u8 st = inb(io + ATA_REG_STATUS);
    if (st & ATA_SR_ERR) {
        (void)inb(io + ATA_REG_ERROR);
        return -1;
    }
    return 0;
}

int ide_atapi_read_sector(int drive_idx, u32 lba, u8* buffer) {
    if (drive_idx < 0 || drive_idx >= IDE_MAX_DRIVES) return -1;
    struct IdeDrive* drv = &ide_drives[drive_idx];
    if (!drv->present || !drv->is_cdrom) return -1;

    /* Retry: handle UNIT ATTENTION after media swap and spin-up delays */
    for (int attempt = 0; attempt < 5; attempt++) {
        if (atapi_read_once(drv, lba, buffer) == 0) {
            ide_sectors_read += 4;
            return 0;
        }
        u16 io = (drv->bus == 0) ? ATA_PRIMARY_IO : ATA_SECONDARY_IO;
        (void)inb(io + ATA_REG_ERROR);
        (void)inb(io + ATA_REG_STATUS);
        for (volatile int d = 0; d < 200000; d++) {} /* ~short settle */
    }
    return -1;
}

/* Probe whether the given CD drive has a readable ISO9660 volume.
 * Returns 1 if a CD001 volume descriptor was found. */
int ide_atapi_probe_iso(int drive_idx) {
    if (drive_idx < 0 || drive_idx >= IDE_MAX_DRIVES) return 0;
    struct IdeDrive* drv = &ide_drives[drive_idx];
    if (!drv->present || !drv->is_cdrom) return 0;

    static u8 buf[2048];
    /* Walk the Volume Descriptor Set starting at LBA 16 */
    for (u32 lba = 16; lba < 48; lba++) {
        if (ide_atapi_read_sector(drive_idx, lba, buf) != 0) return 0;
        if (buf[1] != 'C' || buf[2] != 'D' ||
            buf[3] != '0' || buf[4] != '0' || buf[5] != '1') return 0;
        u8 t = buf[0];
        if (t == 255) break;      /* terminator */
        if (t == 1) return 1;     /* Primary Volume Descriptor */
        /* 0 = El Torito boot record, 2 = supplementary, ... keep looking */
    }
    return 0;
}

int ide_read_sectors(int drive_idx, u32 lba, u8 count, u8* buffer) {
    if (drive_idx < 0 || drive_idx >= IDE_MAX_DRIVES) return -1;
    struct IdeDrive* drv = &ide_drives[drive_idx];
    if (!drv->present) return -1;

    u16 io = (drv->bus == 0) ? ATA_PRIMARY_IO : ATA_SECONDARY_IO;
    u16 ctrl = (drv->bus == 0) ? ATA_PRIMARY_CTRL : ATA_SECONDARY_CTRL;

    if (ide_wait_not_busy(io) != 0) return -1;

    /* Select drive + LBA bits 24..27 */
    outb(io + ATA_REG_DRIVE_HEAD, 0xE0 | (drv->slave << 4) | ((lba >> 24) & 0x0F));
    ide_delay_400ns(ctrl);
    ide_delay_400ns(ctrl); /* Extra settling time for VMware */

    /* VMware requires BSY=0 AND DRDY=1 after drive selection before proceeding */
    if (ide_wait_drdy(io) != 0) return -1;

    outb(io + ATA_REG_SECCOUNT, count);
    outb(io + ATA_REG_LBA_LO, (u8)lba);
    outb(io + ATA_REG_LBA_MID, (u8)(lba >> 8));
    outb(io + ATA_REG_LBA_HI, (u8)(lba >> 16));
    outb(io + ATA_REG_COMMAND, ATA_CMD_READ_PIO);

    u8* ptr = buffer;
    int num_sectors = (count == 0) ? 256 : count;

    for (int s = 0; s < num_sectors; s++) {
        ide_delay_400ns(ctrl);
        if (ide_wait_not_busy(io) != 0) return -1;
        if (ide_wait_drq(io) != 0) return -1;

        for (int w = 0; w < 256; w++) {
            u16 val = inw(io + ATA_REG_DATA);
            *ptr++ = (u8)(val & 0xFF);
            *ptr++ = (u8)(val >> 8);
        }
    }

    ide_sectors_read += (u32)num_sectors;
    return 0;
}

int ide_write_sectors(int drive_idx, u32 lba, u8 count, const u8* buffer) {
    if (drive_idx < 0 || drive_idx >= IDE_MAX_DRIVES) return -1;
    struct IdeDrive* drv = &ide_drives[drive_idx];
    if (!drv->present) return -1;

    u16 io   = (drv->bus == 0) ? ATA_PRIMARY_IO   : ATA_SECONDARY_IO;
    u16 ctrl = (drv->bus == 0) ? ATA_PRIMARY_CTRL : ATA_SECONDARY_CTRL;

    if (ide_wait_not_busy(io) != 0) { serial_print("[IDE] wr err: bsy1\n"); return -1; }

    /* Select drive + LBA bits 24..27 */
    outb(io + ATA_REG_DRIVE_HEAD, 0xE0 | (drv->slave << 4) | ((lba >> 24) & 0x0F));
    ide_delay_400ns(ctrl);
    ide_delay_400ns(ctrl); /* Extra settling time for VMware */

    /* VMware requires BSY=0 AND DRDY=1 after drive selection before proceeding */
    if (ide_wait_drdy(io) != 0) { serial_print("[IDE] wr err: drdy\n"); return -1; }

    outb(io + ATA_REG_SECCOUNT, count);
    outb(io + ATA_REG_LBA_LO,  (u8)lba);
    outb(io + ATA_REG_LBA_MID, (u8)(lba >> 8));
    outb(io + ATA_REG_LBA_HI,  (u8)(lba >> 16));
    outb(io + ATA_REG_COMMAND, ATA_CMD_WRITE_PIO);

    const u8* ptr = buffer;
    int num_sectors = (count == 0) ? 256 : count;

    for (int s = 0; s < num_sectors; s++) {
        ide_delay_400ns(ctrl);
        if (ide_wait_not_busy(io) != 0) { serial_print("[IDE] wr err: bsy2\n"); return -1; }
        if (ide_wait_drq(io) != 0) { serial_print("[IDE] wr err: drq\n"); return -1; }

        for (int w = 0; w < 256; w++) {
            u16 val = (u16)ptr[0] | ((u16)ptr[1] << 8);
            ptr += 2;
            outw(io + ATA_REG_DATA, val);
        }
    }

    /* Wait for drive to finish, then flush cache */
    ide_delay_400ns(ctrl);
    ide_wait_not_busy(io);
    outb(io + ATA_REG_COMMAND, ATA_CMD_CACHE_FLUSH);
    ide_delay_400ns(ctrl);
    ide_wait_not_busy(io);

    ide_sectors_written += (u32)num_sectors;
    return 0;
}
int ide_read_partitions(int drive_idx, struct MbrPartition* parts, int max_parts) {
    static u8 mbr[512];
    if (ide_read_sectors(drive_idx, 0, 1, mbr) != 0) return -1;

    /* Verify MBR signature 0x55, 0xAA */
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) return -1;

    int valid_parts = 0;
    int limit = (max_parts > 4) ? 4 : max_parts;

    for (int i = 0; i < limit; i++) {
        int off = 0x1BE + (i * 16);
        u8 bootable = mbr[off];
        u8 ptype = mbr[off + 4];
        u32 start_lba = *(u32*)&mbr[off + 8];
        u32 count = *(u32*)&mbr[off + 12];

        parts[i].bootable = (bootable == 0x80) ? 1 : 0;
        parts[i].type = ptype;
        parts[i].start_lba = start_lba;
        parts[i].sector_count = count;
        parts[i].size_mb = count / 2048;

        if (ptype != 0 && count > 0) valid_parts++;
    }

    return valid_parts;
}

int ide_write_mbr_partition(int drive_idx, u32 start_lba, u32 sector_count, u8 type) {
    static u8 mbr[512];
    /* Initialize with genuine GRUB MBR boot code */
    my_memcpy(mbr, grub_boot_img, 512);

    /* Patch GRUB MBR core pointer */
    u32 first_lba_lo = 1;
    u32 first_lba_hi = 0;
    my_memcpy(&mbr[0x5C], &first_lba_lo, 4);
    my_memcpy(&mbr[0x60], &first_lba_hi, 4);
    mbr[0x64] = 0xFF; /* Use BIOS boot drive */

    /* Clear NT signature and all 4 partition entries (70 bytes starting at 0x1B8..0x1FD) */
    my_memset(&mbr[0x1B8], 0, 70);
    u32 disk_sig = 0x19842026;
    my_memcpy(&mbr[0x1B8], &disk_sig, 4);

    /* Write Partition 1: CHS values */
    u32 end_lba = start_lba + sector_count - 1;
    u32 c = end_lba / (63 * 255);
    u32 h = (end_lba / 63) % 255;
    u32 s = (end_lba % 63) + 1;
    if (c > 1023) { c = 1023; h = 254; s = 63; }

    mbr[0x1BE] = 0x80; /* Bootable / Active */
    mbr[0x1BF] = 32;   /* CHS start head 32 */
    mbr[0x1C0] = 33;   /* CHS start sector 33 */
    mbr[0x1C1] = 0;    /* CHS start cyl 0 */
    mbr[0x1C2] = type ? type : 0x0C; /* FAT32 LBA */
    mbr[0x1C3] = (u8)h;
    mbr[0x1C4] = (u8)(s | ((c >> 8) << 6));
    mbr[0x1C5] = (u8)(c & 0xFF);

    *(u32*)&mbr[0x1BE + 8]  = start_lba;
    *(u32*)&mbr[0x1BE + 12] = sector_count;

    /* Signature */
    mbr[510] = 0x55;
    mbr[511] = 0xAA;

    serial_print("[IDE] ide_write_mbr_partition on drive ");
    serial_print_dec(drive_idx);
    serial_print(", start LBA: ");
    serial_print_dec(start_lba);
    serial_print(", sectors: ");
    serial_print_dec(sector_count);
    serial_print("\n");

    int r = ide_write_sectors(drive_idx, 0, 1, mbr);
    if (r == 0 && start_lba >= 2048) {
        static u8 zsec[512];
        my_memset(zsec, 0, 512);
        ide_write_sectors(drive_idx, 2047, 1, zsec);
    }
    return r;
}

int ide_format_fat32(int drive_idx, u32 start_lba, u32 sector_count, const char* label) {
    static u8 sector[512];
    my_memset(sector, 0, 512);

    /* Determine sectors per cluster so that clusters >= 65525 (valid FAT32) */
    u8 sec_per_clus = 8;
    while (sec_per_clus > 1 && (sector_count / sec_per_clus) < 66000) {
        sec_per_clus /= 2;
    }

    /* 1. VBR (Volume Boot Record) at start_lba */
    sector[0] = 0xEB; sector[1] = 0x58; sector[2] = 0x90; /* Jump instruction */
    my_memcpy(&sector[3], "MSWIN4.1", 8);                  /* OEM ID */
    *(u16*)&sector[11] = 512;                              /* Bytes per sector */
    sector[13] = sec_per_clus;                             /* Sectors per cluster */
    *(u16*)&sector[14] = 32;                               /* Reserved sectors */
    sector[16] = 2;                                        /* Number of FATs */
    *(u16*)&sector[17] = 0;                                /* Root entries (0 for FAT32) */
    *(u16*)&sector[19] = 0;                                /* Total sectors 16 (0 for FAT32) */
    sector[21] = 0xF8;                                     /* Media descriptor (fixed disk) */
    *(u16*)&sector[22] = 0;                                /* Sectors per FAT 16 */
    *(u16*)&sector[24] = 63;                               /* Sectors per track */
    *(u16*)&sector[26] = 255;                              /* Heads */
    *(u32*)&sector[28] = start_lba;                        /* Hidden sectors */
    *(u32*)&sector[32] = sector_count;                     /* Total sectors 32 */

    /* FAT32 Extended BPB */
    u32 approx_clusters = sector_count / sec_per_clus;
    u32 fat_size = (approx_clusters * 4 + 511) / 512;
    if (fat_size < 32) fat_size = 32;

    u32 data_sectors = sector_count > (32 + 2 * fat_size) ? (sector_count - 32 - 2 * fat_size) : 0;
    u32 clusters = data_sectors / sec_per_clus;

    *(u32*)&sector[36] = fat_size;                         /* Sectors per FAT 32 */
    *(u16*)&sector[40] = 0;                                /* Extended flags */
    *(u16*)&sector[42] = 0;                                /* FS version 0:0 */
    *(u32*)&sector[44] = 2;                                /* Root cluster = 2 */
    *(u16*)&sector[48] = 1;                                /* FSInfo sector = 1 */
    *(u16*)&sector[50] = 6;                                /* Backup boot sector = 6 */
    sector[64] = 0x80;                                     /* BIOS drive 0x80 */
    sector[66] = 0x29;                                     /* Extended boot signature */
    *(u32*)&sector[67] = 0x19842026;                       /* Volume ID */

    /* Volume label: 11 bytes */
    for (int i = 0; i < 11; i++) sector[71 + i] = ' ';
    if (label && label[0]) {
        for (int i = 0; label[i] && i < 11; i++) sector[71 + i] = label[i];
    } else {
        my_memcpy(&sector[71], "BRICKOS_SYS", 11);
    }
    my_memcpy(&sector[82], "FAT32   ", 8);
    sector[510] = 0x55;
    sector[511] = 0xAA;

    /* Write Sector 0 (VBR) and Sector 6 (Backup VBR) */
    ide_write_sectors(drive_idx, start_lba, 1, sector);
    ide_write_sectors(drive_idx, start_lba + 6, 1, sector);

    /* 2. FSInfo Sector at start_lba + 1 */
    my_memset(sector, 0, 512);
    *(u32*)&sector[0]   = 0x41615252; /* Lead signature "RRaA" */
    *(u32*)&sector[484] = 0x61417272; /* Struct signature "rrAa" */
    *(u32*)&sector[488] = clusters > 1 ? (clusters - 1) : 0; /* Free cluster count */
    *(u32*)&sector[492] = 3;           /* Next free cluster hint */
    sector[510] = 0x55; sector[511] = 0xAA;
    ide_write_sectors(drive_idx, start_lba + 1, 1, sector);
    ide_write_sectors(drive_idx, start_lba + 7, 1, sector);

    /* 3. Initialize FAT 1 and FAT 2 first sectors */
    my_memset(sector, 0, 512);
    *(u32*)&sector[0] = 0x0FFFFFF8; /* Cluster 0: Media byte F8 */
    *(u32*)&sector[4] = 0x0FFFFFFF; /* Cluster 1: EOF mark */
    *(u32*)&sector[8] = 0x0FFFFFFF; /* Cluster 2: Root dir EOF mark */

    u32 fat1_lba = start_lba + 32;
    u32 fat2_lba = fat1_lba + fat_size;

    ide_write_sectors(drive_idx, fat1_lba, 1, sector);
    ide_write_sectors(drive_idx, fat2_lba, 1, sector);

    /* Clear initial sectors of FAT tables */
    my_memset(sector, 0, 512);
    for (u32 s = 1; s < 32 && s < fat_size; s++) {
        ide_write_sectors(drive_idx, fat1_lba + s, 1, sector);
        ide_write_sectors(drive_idx, fat2_lba + s, 1, sector);
    }

    /* 4. Initialize Root Directory (Cluster 2 at fat2_lba + fat_size) */
    u32 root_lba = fat2_lba + fat_size;
    my_memset(sector, 0, 512);
    for (int i = 0; i < 11; i++) sector[i] = ' ';
    if (label && label[0]) {
        for (int i = 0; label[i] && i < 11; i++) sector[i] = label[i];
    } else {
        my_memcpy(sector, "BRICKOS_SYS", 11);
    }
    sector[11] = 0x08; /* Volume ID attribute */
    ide_write_sectors(drive_idx, root_lba, 1, sector);

    /* Clear remaining sectors of root cluster */
    my_memset(sector, 0, 512);
    for (u8 s = 1; s < sec_per_clus; s++) {
        ide_write_sectors(drive_idx, root_lba + s, 1, sector);
    }

    return 0;
}

/* ============================================================
 * FAT32 File Population Helpers
 * Copies OS files from src_drive FAT32 partition to dst_drive
 * ============================================================ */

static u8 _f32_fat_buf[512];  /* used by f32_next / f32_set */
static u8 _f32_cpy_buf[512];  /* used by sector copy loop   */

/* Read next cluster in FAT32 chain */
static u32 f32_next(int drv, u32 fat1_lba, u32 clust) {
    u32 off  = clust * 4;
    u32 sec  = off / 512;
    u32 ent  = off % 512;
    if (ide_read_sectors(drv, fat1_lba + sec, 1, _f32_fat_buf) != 0)
        return 0x0FFFFFFF;
    u32 val;
    my_memcpy(&val, _f32_fat_buf + ent, 4);
    return val & 0x0FFFFFFF;
}

/* Write FAT32 entry to both FAT1 and FAT2 */
static int f32_set(int drv, u32 f1, u32 f2, u32 clust, u32 val) {
    u32 off = clust * 4;
    u32 sec = off / 512;
    u32 ent = off % 512;
    val &= 0x0FFFFFFF;

    if (ide_read_sectors(drv, f1 + sec, 1, _f32_fat_buf) != 0) return -1;
    my_memcpy(_f32_fat_buf + ent, &val, 4);
    if (ide_write_sectors(drv, f1 + sec, 1, _f32_fat_buf) != 0) return -1;

    if (ide_read_sectors(drv, f2 + sec, 1, _f32_fat_buf) != 0) return -1;
    my_memcpy(_f32_fat_buf + ent, &val, 4);
    if (ide_write_sectors(drv, f2 + sec, 1, _f32_fat_buf) != 0) return -1;

    return 0;
}

/* Compute absolute LBA of a cluster start */
static u32 f32_clba(u32 data_lba, u8 spc, u32 clust) {
    return data_lba + (clust - 2) * (u32)spc;
}

/* Search a directory cluster chain for an 8.3 entry matching name11.
   Returns 1 on success; fills *out_clust and *out_size. */
static int f32_find(int drv, u32 fat1_lba, u32 data_lba, u8 spc,
                    u32 dir_clust, const char* name11,
                    u32* out_clust, u32* out_size)
{
    static u8 dir_buf[512];
    u32 c = dir_clust;
    while (c < 0x0FFFFFF8) {
        for (u8 s = 0; s < spc; s++) {
            if (ide_read_sectors(drv, f32_clba(data_lba, spc, c) + s, 1, dir_buf) != 0)
                return 0;
            for (int i = 0; i < 512; i += 32) {
                if (dir_buf[i] == 0x00) return 0; /* End of directory */
                if ((u8)dir_buf[i] == 0xE5) continue; /* Deleted */
                if (dir_buf[i + 11] == 0x0F) continue; /* LFN entry */
                int match = 1;
                for (int j = 0; j < 11; j++) {
                    if (dir_buf[i + j] != (u8)name11[j]) { match = 0; break; }
                }
                if (match) {
                    u16 chi, clo;
                    my_memcpy(&chi, dir_buf + i + 20, 2);
                    my_memcpy(&clo, dir_buf + i + 26, 2);
                    *out_clust = ((u32)chi << 16) | clo;
                    my_memcpy(out_size, dir_buf + i + 28, 4);
                    return 1;
                }
            }
        }
        c = f32_next(drv, fat1_lba, c);
    }
    return 0;
}

/* Copy a file from src FAT32 to dst FAT32.
   Allocates clusters on dst starting at *next_free (updated on return).
   Returns first allocated cluster (0 on error). */
static u32 f32_copy_file(
    int src_drv, u32 src_fat1, u8 src_spc, u32 src_data, u32 src_first,
    u32 file_size,
    int dst_drv, u32 dst_f1, u32 dst_f2, u8 dst_spc, u32 dst_data,
    u32* next_free)
{
    if (file_size == 0 || src_first < 2) return 0;

    u32 bpc        = (u32)dst_spc * 512;
    u32 total_clust = (file_size + bpc - 1) / bpc;
    if (total_clust == 0) total_clust = 1;

    u32 dst_first = *next_free;
    u32 dst_prev  = 0;
    u32 dst_c     = dst_first;
    u32 src_c     = src_first;

    for (u32 ci = 0; ci < total_clust; ci++) {
        /* Copy one cluster sector by sector */
        u8 lim = src_spc < dst_spc ? src_spc : dst_spc;
        for (u8 s = 0; s < lim; s++) {
            if (ide_read_sectors(src_drv,
                    f32_clba(src_data, src_spc, src_c) + s, 1, _f32_cpy_buf) != 0)
                return 0;
            if (ide_write_sectors(dst_drv,
                    f32_clba(dst_data, dst_spc, dst_c) + s, 1, _f32_cpy_buf) != 0)
                return 0;
        }

        /* Link FAT chain */
        if (dst_prev != 0)
            f32_set(dst_drv, dst_f1, dst_f2, dst_prev, dst_c);
        f32_set(dst_drv, dst_f1, dst_f2, dst_c, 0x0FFFFFFF); /* EOF */

        dst_prev = dst_c++;

        /* Advance source cluster */
        if (ci + 1 < total_clust) {
            src_c = f32_next(src_drv, src_fat1, src_c);
            if (src_c >= 0x0FFFFFF8) break;
        }
    }

    *next_free = dst_c;
    return dst_first;
}

/* Write a single 32-byte FAT32 directory entry at slot *slot in buf */
static void f32_dirent(u8* buf, int* slot,
                       const char* name11, u8 attr, u32 clust, u32 size)
{
    u8* e = buf + (*slot) * 32;
    my_memset(e, 0, 32);
    my_memcpy(e, name11, 11);
    e[11] = attr;
    u16 chi = (u16)(clust >> 16);
    u16 clo = (u16)(clust & 0xFFFF);
    my_memcpy(e + 20, &chi, 2);
    my_memcpy(e + 26, &clo, 2);
    my_memcpy(e + 28, &size, 4);
    (*slot)++;
}

/*
 * ide_populate_fat32_files
 *
 * After ide_format_fat32 creates an empty FAT32 volume on dst_drive, this
 * function reads /BOOT/KERNEL.ELF, /BOOT/RAMDISK.IMG, and
 * /BOOT/GRUB/GRUB.CFG from src_drive (partition at LBA 2048) and writes
 * them into the dst_drive FAT32 partition at dst_start_lba.
 *
 * Returns 0 on success, negative on error.
 */
int ide_populate_fat32_files(int src_drv, int dst_drv, u32 dst_start_lba)
{
    static u8 vbr[512];
    static u8 dir_sec[512];

    /* ---- Read source FAT32 BPB (partition at LBA 2048) ---- */
    u32 src_start = 2048;
    if (ide_read_sectors(src_drv, src_start, 1, vbr) != 0) return -1;

    u16 src_res16; my_memcpy(&src_res16, vbr + 14, 2);
    u32 src_res   = src_res16;
    u32 src_fatsz; my_memcpy(&src_fatsz, vbr + 36, 4);
    u8  src_spc   = vbr[13];
    u32 src_f1    = src_start + src_res;
    u32 src_data  = src_f1 + 2 * src_fatsz;

    /* ---- Read destination FAT32 BPB ---- */
    if (ide_read_sectors(dst_drv, dst_start_lba, 1, vbr) != 0) return -2;

    u16 dst_res16; my_memcpy(&dst_res16, vbr + 14, 2);
    u32 dst_res   = dst_res16;
    u32 dst_fatsz; my_memcpy(&dst_fatsz, vbr + 36, 4);
    u8  dst_spc   = vbr[13];
    u32 dst_f1    = dst_start_lba + dst_res;
    u32 dst_f2    = dst_f1 + dst_fatsz;
    u32 dst_data  = dst_f1 + 2 * dst_fatsz;

    /* Next free cluster on dst (0,1 reserved; 2=root; start allocating at 3) */
    u32 nf = 3;

    /* ---- Locate source files ---- */
    u32 src_boot_clust = 0, dummy_sz = 0;
    if (!f32_find(src_drv, src_f1, src_data, src_spc, 2,
                  "BOOT       ", &src_boot_clust, &dummy_sz))
        return -3;

    u32 src_grub_clust = 0;
    if (!f32_find(src_drv, src_f1, src_data, src_spc, src_boot_clust,
                  "GRUB       ", &src_grub_clust, &dummy_sz))
        return -4;

    u32 src_kernel_clust = 0, kernel_size = 0;
    int has_kernel = f32_find(src_drv, src_f1, src_data, src_spc, src_boot_clust,
                              "KERNEL  ELF", &src_kernel_clust, &kernel_size);

    u32 src_rdisk_clust = 0, rdisk_size = 0;
    int has_rdisk = f32_find(src_drv, src_f1, src_data, src_spc, src_boot_clust,
                             "RAMDISK IMG", &src_rdisk_clust, &rdisk_size);

    u32 src_cfg_clust = 0, cfg_size = 0;
    int has_cfg = f32_find(src_drv, src_f1, src_data, src_spc, src_grub_clust,
                           "GRUB    CFG", &src_cfg_clust, &cfg_size);

    /* ---- Allocate dst directory clusters ---- */
    /* Cluster 3: /BOOT directory */
    u32 dst_boot_clust = nf++;
    f32_set(dst_drv, dst_f1, dst_f2, dst_boot_clust, 0x0FFFFFFF);

    /* Cluster 4: /BOOT/GRUB directory */
    u32 dst_grub_clust = nf++;
    f32_set(dst_drv, dst_f1, dst_f2, dst_grub_clust, 0x0FFFFFFF);

    /* ---- Copy files ---- */
    u32 dst_cfg_clust = 0;
    if (has_cfg)
        dst_cfg_clust = f32_copy_file(
            src_drv, src_f1, src_spc, src_data, src_cfg_clust, cfg_size,
            dst_drv, dst_f1, dst_f2, dst_spc, dst_data, &nf);

    u32 dst_kernel_clust = 0;
    if (has_kernel)
        dst_kernel_clust = f32_copy_file(
            src_drv, src_f1, src_spc, src_data, src_kernel_clust, kernel_size,
            dst_drv, dst_f1, dst_f2, dst_spc, dst_data, &nf);

    u32 dst_rdisk_clust = 0;
    if (has_rdisk)
        dst_rdisk_clust = f32_copy_file(
            src_drv, src_f1, src_spc, src_data, src_rdisk_clust, rdisk_size,
            dst_drv, dst_f1, dst_f2, dst_spc, dst_data, &nf);

    /* ---- Write directory structures ---- */
    int slot;

    /* Root Dir (cluster 2): add BOOT entry after volume label */
    u32 root_lba = dst_data; /* cluster 2, sector 0 */
    if (ide_read_sectors(dst_drv, root_lba, 1, dir_sec) != 0) return -5;
    /* Find first free slot (slot 0 = volume label written by ide_format_fat32) */
    slot = 0;
    while (slot < 16 && dir_sec[slot * 32] != 0x00) slot++;
    f32_dirent(dir_sec, &slot, "BOOT       ", 0x10, dst_boot_clust, 0);
    if (ide_write_sectors(dst_drv, root_lba, 1, dir_sec) != 0) return -6;

    /* /BOOT dir (cluster dst_boot_clust) */
    u32 boot_lba = f32_clba(dst_data, dst_spc, dst_boot_clust);
    my_memset(dir_sec, 0, 512);
    slot = 0;
    f32_dirent(dir_sec, &slot, ".          ", 0x10, dst_boot_clust, 0);
    f32_dirent(dir_sec, &slot, "..         ", 0x10, 0,              0);
    f32_dirent(dir_sec, &slot, "GRUB       ", 0x10, dst_grub_clust, 0);
    if (has_kernel)
        f32_dirent(dir_sec, &slot, "KERNEL  ELF", 0x20, dst_kernel_clust, kernel_size);
    if (has_rdisk)
        f32_dirent(dir_sec, &slot, "RAMDISK IMG", 0x20, dst_rdisk_clust, rdisk_size);
    if (ide_write_sectors(dst_drv, boot_lba, 1, dir_sec) != 0) return -7;
    my_memset(dir_sec, 0, 512);
    for (u8 s = 1; s < dst_spc; s++)
        ide_write_sectors(dst_drv, boot_lba + s, 1, dir_sec);

    /* /BOOT/GRUB dir (cluster dst_grub_clust) */
    u32 grub_lba = f32_clba(dst_data, dst_spc, dst_grub_clust);
    my_memset(dir_sec, 0, 512);
    slot = 0;
    f32_dirent(dir_sec, &slot, ".          ", 0x10, dst_grub_clust, 0);
    f32_dirent(dir_sec, &slot, "..         ", 0x10, dst_boot_clust, 0);
    if (has_cfg)
        f32_dirent(dir_sec, &slot, "GRUB    CFG", 0x20, dst_cfg_clust, cfg_size);
    if (ide_write_sectors(dst_drv, grub_lba, 1, dir_sec) != 0) return -8;
    my_memset(dir_sec, 0, 512);
    for (u8 s = 1; s < dst_spc; s++)
        ide_write_sectors(dst_drv, grub_lba + s, 1, dir_sec);

    /* Update FSInfo free cluster count */
    if (ide_read_sectors(dst_drv, dst_start_lba + 1, 1, dir_sec) == 0) {
        u32 total_clusts = dst_fatsz * 512 / 4;
        u32 free_clusts  = (total_clusts > nf) ? (total_clusts - nf) : 0;
        my_memcpy(dir_sec + 488, &free_clusts, 4);
        my_memcpy(dir_sec + 492, &nf, 4);
        ide_write_sectors(dst_drv, dst_start_lba + 1, 1, dir_sec);
        /* Backup FSInfo at sector 7 */
        ide_write_sectors(dst_drv, dst_start_lba + 7, 1, dir_sec);
    }

    return 0;
}

int ide_install_bootloader(int src_drive, int dst_drive, u32 part_start_lba, u32 part_sectors) {
    static u8 sector[512];

    serial_print("[IDE] ide_install_bootloader: src=");
    serial_print_dec(src_drive);
    serial_print(" dst=");
    serial_print_dec(dst_drive);
    serial_print(" start_lba=");
    serial_print_dec(part_start_lba);
    serial_print("\n");

    /* 1. Initialize MBR from GRUB template */
    my_memcpy(sector, grub_boot_img, 512);

    u32 first_lba_lo = 1;
    u32 first_lba_hi = 0;
    my_memcpy(&sector[0x5C], &first_lba_lo, 4);
    my_memcpy(&sector[0x60], &first_lba_hi, 4);
    sector[0x64] = 0xFF; /* BIOS boot drive */

    /* Clear NT signature and all 4 partition entries (70 bytes at 0x1B8..0x1FD) */
    my_memset(&sector[0x1B8], 0, 70);
    u32 disk_sig = 0x19842026;
    my_memcpy(&sector[0x1B8], &disk_sig, 4);

    /* Update Partition 1 entry in MBR at 0x1BE */
    u32 end_lba = part_start_lba + part_sectors - 1;
    u32 c = end_lba / (63 * 255);
    u32 h = (end_lba / 63) % 255;
    u32 s = (end_lba % 63) + 1;
    if (c > 1023) { c = 1023; h = 254; s = 63; }

    sector[0x1BE] = 0x80; /* Bootable / Active */
    sector[0x1BF] = 32;   /* Start Head 32 */
    sector[0x1C0] = 33;   /* Start Sector 33 (1-based), Cyl high 0 */
    sector[0x1C1] = 0;    /* Start Cyl 0 */
    sector[0x1C2] = 0x0C; /* FAT32 LBA */
    sector[0x1C3] = (u8)h;
    sector[0x1C4] = (u8)(s | ((c >> 8) << 6));
    sector[0x1C5] = (u8)(c & 0xFF);
    *(u32*)&sector[0x1BE + 8]  = part_start_lba;
    *(u32*)&sector[0x1BE + 12] = part_sectors;

    sector[510] = 0x55;
    sector[511] = 0xAA;

    /* Write MBR to dst_drive */
    if (ide_write_sectors(dst_drive, 0, 1, sector) != 0) {
        serial_print("[IDE] ERROR: Failed to write MBR to dst_drive!\n");
        return -1;
    }

    /* 2. Write core.img to sectors 1..N of dst_drive.
     *    ISO mode: src==dst (CD-ROM is ATAPI, not ATA), use embedded core_hdd_img.
     *    HDD mode: src!=dst, copy from src. */
    {
        extern int iso_boot_mode;
        int use_embedded = (src_drive == dst_drive) || iso_boot_mode;

        if (!use_embedded && src_drive != dst_drive) {
            /* Verify src has actual data at sector 1 */
            if (ide_read_sectors(src_drive, 1, 1, sector) != 0) {
                use_embedded = 1;
            } else {
                int all_zero = 1;
                for (int _zi = 0; _zi < 512; _zi++) {
                    if (sector[_zi]) { all_zero = 0; break; }
                }
                if (all_zero) use_embedded = 1;
            }
        }

        if (use_embedded) {
            serial_print("[IDE] ISO mode: writing embedded grub_core_hdd_img...\n");
            u32 num_sec = (grub_core_hdd_img_len + 511) / 512;
            for (u32 s = 0; s < num_sec; s++) {
                u32 off = s * 512;
                u32 n   = grub_core_hdd_img_len - off;
                if (n > 512) n = 512;
                my_memcpy(sector, grub_core_hdd_img + off, n);
                my_memset(sector + n, 0, 512 - n);
                if (ide_write_sectors(dst_drive, s + 1, 1, sector) != 0) {
                    serial_print("[IDE] Embedded core write failed at sector ");
                    serial_print_dec(s + 1);
                    serial_print("\n");
                    return -2;
                }
            }
            serial_print("[IDE] Embedded grub_core_hdd_img written OK.\n");
        } else {
            serial_print("[IDE] Copying GRUB core.img sectors (1..512)...\n");
            int err_count = 0;
            for (u32 s = 1; s <= 512; s++) {
                if (ide_read_sectors(src_drive, s, 1, sector) != 0) {
                    serial_print("[IDE] Read core sector failed: ");
                    serial_print_dec(s);
                    serial_print("\n");
                    err_count++;
                    break;
                }
                if (ide_write_sectors(dst_drive, s, 1, sector) != 0) {
                    serial_print("[IDE] Write core sector failed: ");
                    serial_print_dec(s);
                    serial_print("\n");
                    err_count++;
                    break;
                }
            }
            if (err_count == 0) {
                serial_print("[IDE] GRUB core.img copied successfully.\n");
            }
        }
    }

    return 0;
}

int ide_install_system(int src_drive, int dst_drive, u32 part_start_lba, u32 part_sectors) {
    static u8 buf[512];

    serial_print("[IDE] ide_install_system: src=");
    serial_print_dec(src_drive);
    serial_print(" dst=");
    serial_print_dec(dst_drive);
    serial_print(" sectors=");
    serial_print_dec(part_sectors);
    serial_print("\n");

    /* 1. Install GRUB MBR and core.img (sectors 0..435) */
    if (ide_install_bootloader(src_drive, dst_drive, part_start_lba, part_sectors) != 0) {
        serial_print("[IDE] ide_install_bootloader failed!\n");
        return -1;
    }

    /* 2. Install FAT32 partition with OS files.
     *    ISO mode: src==dst (CD-ROM ATAPI not visible as ATA), format+write from RAM.
     *    HDD mode: copy sectors 2048..3072 from src to dst. */
    {
        extern int iso_boot_mode;
        int iso_mode = (src_drive == dst_drive) || iso_boot_mode;

        if (!iso_mode && src_drive != dst_drive) {
            /* Check src FAT32 signature at LBA 2048 */
            if (ide_read_sectors(src_drive, 2048, 1, buf) == 0) {
                u8 f = 0x46, a = 0x41, t = 0x54, three = 0x33;
                if (!(buf[82]==f && buf[83]==a && buf[84]==t && buf[85]==three))
                    iso_mode = 1;
            } else {
                iso_mode = 1;
            }
        }

        if (!iso_mode) {
            serial_print("[IDE] Copying FAT32 system partition (sectors 2048..3072)...\n");
            for (u32 s = 2048; s <= 3072; s++) {
                if (ide_read_sectors(src_drive, s, 1, buf) != 0) {
                    serial_print("[IDE] Read failed at sector ");
                    serial_print_dec(s);
                    serial_print("\n");
                    return -2;
                }
                if (s == 2048 || s == 2054) *(u32*)&buf[32] = part_sectors;
                if (ide_write_sectors(dst_drive, s, 1, buf) != 0) {
                    serial_print("[IDE] Write failed at sector ");
                    serial_print_dec(s);
                    serial_print("\n");
                    return -3;
                }
            }
            serial_print("[IDE] FAT32 system partition copied successfully!\n");
        } else {
            serial_print("[IDE] ISO mode: formatting FAT32 and installing from memory...\n");
            if (ide_format_fat32(dst_drive, part_start_lba, part_sectors, "BRICKOS_SYS") != 0) {
                serial_print("[IDE] FAT32 format failed!\n");
                return -4;
            }
            if (ide_install_files_from_memory(dst_drive, part_start_lba) != 0) {
                serial_print("[IDE] ide_install_files_from_memory failed!\n");
                return -5;
            }
        }
    }

    return 0;
}


/* ================================================================
 * ISO Boot Install: write files from GRUB module data in RAM
 * Used when booting from CD-ROM (no ATA source available).
 * install_kernel_data / install_ramdisk_data are set by kernel_main
 * from extra GRUB multiboot modules.
 * ================================================================ */

/* Write a memory buffer as a file into dst FAT32.
   Returns first cluster allocated (0 on error). */
static u32 f32_write_mem_file(
    const u8* data, u32 file_size,
    int dst_drv, u32 dst_f1, u32 dst_f2, u8 dst_spc, u32 dst_data,
    u32* next_free)
{
    if (!data || file_size == 0) return 0;
    u32 bpc = (u32)dst_spc * 512;
    u32 total_clust = (file_size + bpc - 1) / bpc;
    if (total_clust == 0) total_clust = 1;

    u32 dst_first = *next_free;
    u32 dst_prev  = 0;
    u32 dst_c     = dst_first;

    for (u32 ci = 0; ci < total_clust; ci++) {
        for (u8 s = 0; s < dst_spc; s++) {
            static u8 _mf_sec[512];
            u32 file_off = (ci * (u32)dst_spc + s) * 512;
            u32 n = (file_size > file_off) ? (file_size - file_off) : 0;
            if (n > 512) n = 512;
            my_memcpy(_mf_sec, data + file_off, n);
            my_memset(_mf_sec + n, 0, 512 - n);
            if (ide_write_sectors(dst_drv, f32_clba(dst_data, dst_spc, dst_c) + s, 1, _mf_sec) != 0)
                return 0;
        }
        if (dst_prev != 0)
            f32_set(dst_drv, dst_f1, dst_f2, dst_prev, dst_c);
        f32_set(dst_drv, dst_f1, dst_f2, dst_c, 0x0FFFFFFF);
        dst_prev = dst_c++;
    }
    *next_free = dst_c;
    return dst_first;
}

static const char hdd_grub_cfg_str[] =
    "set timeout=0\nset default=0\n\n"
    "insmod all_video\ninsmod vbe\ninsmod vga\n"
    "insmod multiboot\ninsmod part_msdos\ninsmod fat\ninsmod search\n\n"
    "menuentry \"BrickOS\" {\n"
    "    search --set=root --file /boot/kernel.elf\n"
    "    multiboot /boot/kernel.elf\n"
    "    module /boot/ramdisk.img\n"
    "    boot\n"
    "}\n";

int ide_install_files_from_memory(int dst_drv, u32 dst_start_lba) {
    extern u8*  install_kernel_data;
    extern u32  install_kernel_size;
    extern u8*  install_ramdisk_data;
    extern u32  install_ramdisk_size;

    if (!install_kernel_data || install_kernel_size == 0) {
        serial_print("[IDE] ISO install: no kernel module data!\n");
        return -1;
    }
    if (!install_ramdisk_data || install_ramdisk_size == 0) {
        serial_print("[IDE] ISO install: no ramdisk module data!\n");
        return -1;
    }

    static u8 vbr[512];
    static u8 dir_sec[512];

    if (ide_read_sectors(dst_drv, dst_start_lba, 1, vbr) != 0) {
        serial_print("[IDE] ISO install: cannot read dst VBR!\n");
        return -2;
    }

    u16 dst_res16; my_memcpy(&dst_res16, vbr + 14, 2);
    u32 dst_res   = dst_res16;
    u32 dst_fatsz; my_memcpy(&dst_fatsz, vbr + 36, 4);
    u8  dst_spc   = vbr[13];
    u32 dst_f1    = dst_start_lba + dst_res;
    u32 dst_f2    = dst_f1 + dst_fatsz;
    u32 dst_data  = dst_f1 + 2 * dst_fatsz;
    u32 nf        = 3;

    u32 dst_boot_clust = nf++;
    f32_set(dst_drv, dst_f1, dst_f2, dst_boot_clust, 0x0FFFFFFF);
    u32 dst_grub_clust = nf++;
    f32_set(dst_drv, dst_f1, dst_f2, dst_grub_clust, 0x0FFFFFFF);

    u32 cfg_size = 0;
    while (hdd_grub_cfg_str[cfg_size]) cfg_size++;
    u32 dst_cfg_clust = f32_write_mem_file(
        (const u8*)hdd_grub_cfg_str, cfg_size,
        dst_drv, dst_f1, dst_f2, dst_spc, dst_data, &nf);

    u32 dst_kernel_clust = f32_write_mem_file(
        install_kernel_data, install_kernel_size,
        dst_drv, dst_f1, dst_f2, dst_spc, dst_data, &nf);

    u32 dst_rdisk_clust = f32_write_mem_file(
        install_ramdisk_data, install_ramdisk_size,
        dst_drv, dst_f1, dst_f2, dst_spc, dst_data, &nf);

    int slot;
    u32 root_lba = dst_data;
    if (ide_read_sectors(dst_drv, root_lba, 1, dir_sec) != 0) return -3;
    slot = 0;
    while (slot < 16 && dir_sec[slot * 32] != 0x00) slot++;
    f32_dirent(dir_sec, &slot, "BOOT       ", 0x10, dst_boot_clust, 0);
    if (ide_write_sectors(dst_drv, root_lba, 1, dir_sec) != 0) return -4;

    u32 boot_lba = f32_clba(dst_data, dst_spc, dst_boot_clust);
    my_memset(dir_sec, 0, 512);
    slot = 0;
    f32_dirent(dir_sec, &slot, ".          ", 0x10, dst_boot_clust, 0);
    f32_dirent(dir_sec, &slot, "..         ", 0x10, 0,              0);
    f32_dirent(dir_sec, &slot, "GRUB       ", 0x10, dst_grub_clust, 0);
    if (dst_kernel_clust)
        f32_dirent(dir_sec, &slot, "KERNEL  ELF", 0x20, dst_kernel_clust, install_kernel_size);
    if (dst_rdisk_clust)
        f32_dirent(dir_sec, &slot, "RAMDISK IMG", 0x20, dst_rdisk_clust,  install_ramdisk_size);
    if (ide_write_sectors(dst_drv, boot_lba, 1, dir_sec) != 0) return -5;
    my_memset(dir_sec, 0, 512);
    for (u8 s = 1; s < dst_spc; s++)
        ide_write_sectors(dst_drv, boot_lba + s, 1, dir_sec);

    u32 grub_lba = f32_clba(dst_data, dst_spc, dst_grub_clust);
    my_memset(dir_sec, 0, 512);
    slot = 0;
    f32_dirent(dir_sec, &slot, ".          ", 0x10, dst_grub_clust, 0);
    f32_dirent(dir_sec, &slot, "..         ", 0x10, dst_boot_clust, 0);
    if (dst_cfg_clust)
        f32_dirent(dir_sec, &slot, "GRUB    CFG", 0x20, dst_cfg_clust, cfg_size);
    if (ide_write_sectors(dst_drv, grub_lba, 1, dir_sec) != 0) return -6;
    my_memset(dir_sec, 0, 512);
    for (u8 s = 1; s < dst_spc; s++)
        ide_write_sectors(dst_drv, grub_lba + s, 1, dir_sec);

    if (ide_read_sectors(dst_drv, dst_start_lba + 1, 1, dir_sec) == 0) {
        u32 total_clusts = dst_fatsz * 512 / 4;
        u32 free_clusts  = (total_clusts > nf) ? (total_clusts - nf) : 0;
        my_memcpy(dir_sec + 488, &free_clusts, 4);
        my_memcpy(dir_sec + 492, &nf, 4);
        ide_write_sectors(dst_drv, dst_start_lba + 1, 1, dir_sec);
        ide_write_sectors(dst_drv, dst_start_lba + 7, 1, dir_sec);
    }

    serial_print("[IDE] ISO install: files written from memory OK.\n");
    return 0;
}

/* ================================================================
 * BrickOS Persistent Configuration Sector
 * LBA 2047 on drive 0 (the gap before the FAT32 partition).
 * Written on OOBE completion and whenever settings change.
 * Read on every boot before showing the OOBE/login screen.
 * ================================================================ */

int brickos_save_config(const struct BrickOSConfig* cfg) {
    static u8 sec[512];
    my_memset(sec, 0, 512);
    my_memcpy(sec, cfg, sizeof(struct BrickOSConfig));
    serial_print("[CFG] Saving config (drive=");
    serial_print_dec(BRICKOS_CFG_DRIVE);
    serial_print(" lba=");
    serial_print_dec(BRICKOS_CFG_LBA);
    serial_print(" drives_found=");
    serial_print_dec(ide_count);
    serial_print(")...\n");

    /* Retry up to 5 times — drive may still be spinning up */
    int r = -1;
    for (int attempt = 0; attempt < 5; attempt++) {
        r = ide_write_sectors(BRICKOS_CFG_DRIVE, BRICKOS_CFG_LBA, 1, sec);
        if (r == 0) break;
        serial_print("[CFG] write attempt ");
        serial_print_dec(attempt + 1);
        serial_print(" failed, retrying...\n");
        /* Busy-wait ~50ms */
        for (volatile int d = 0; d < 2000000; d++) {}
    }
    if (r == 0) serial_print("[CFG] Config saved OK.\n");
    else        serial_print("[CFG] Config save FAILED after retries!\n");
    return r;
}

int brickos_load_config(struct BrickOSConfig* cfg) {
    static u8 sec[512];
    serial_print("[CFG] Loading config (drive=");
    serial_print_dec(BRICKOS_CFG_DRIVE);
    serial_print(" lba=");
    serial_print_dec(BRICKOS_CFG_LBA);
    serial_print(" drives_found=");
    serial_print_dec(ide_count);
    serial_print(")...\n");

    /* Retry read up to 3 times */
    int r = -1;
    for (int attempt = 0; attempt < 3; attempt++) {
        r = ide_read_sectors(BRICKOS_CFG_DRIVE, BRICKOS_CFG_LBA, 1, sec);
        if (r == 0) break;
        for (volatile int d = 0; d < 1000000; d++) {}
    }
    if (r != 0) {
        serial_print("[CFG] Config read failed.\n");
        return -1;
    }
    struct BrickOSConfig* stored = (struct BrickOSConfig*)sec;
    if (stored->magic  != BRICKOS_CFG_MAGIC ||
        stored->magic2 != 0x43666721UL) {
        serial_print("[CFG] No valid config (first boot or fresh install).\n");
        return -2;
    }
    my_memcpy(cfg, sec, sizeof(struct BrickOSConfig));
    serial_print("[CFG] Config loaded OK: oobe_done=");
    serial_print_dec(cfg->oobe_done);
    serial_print(" user=");
    serial_print(cfg->user_name);
    serial_print("\n");
    return 0;
}
