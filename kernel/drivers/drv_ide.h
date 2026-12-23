#ifndef DRV_IDE_H
#define DRV_IDE_H

#include "../core/kernel.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IDE_MAX_DRIVES 4

struct IdeDrive {
    int present;
    int bus;       /* 0: Primary (0x1F0), 1: Secondary (0x170) */
    int slave;     /* 0: Master, 1: Slave */
    int is_cdrom;  /* 1: ATAPI CD-ROM device */
    u32 total_sectors;
    u32 size_mb;
    char model[42];
};

struct MbrPartition {
    u8  bootable;
    u8  type;
    u32 start_lba;
    u32 sector_count;
    u32 size_mb;
};

void ide_init(void);
int  ide_get_drive_count(void);
struct IdeDrive* ide_get_drive(int index);
int  ide_has_cdrom(void);
struct IdeDrive* ide_get_cdrom_drive(void);
int  ide_get_cdrom_drive_index(void);
int  ide_get_cdrom_count(void);
int  ide_get_cdrom_index(int n);
int  ide_atapi_probe_iso(int drive_idx);
extern u32 ide_sectors_read;
extern u32 ide_sectors_written;
int  ide_read_sectors(int drive_idx, u32 lba, u8 count, u8* buffer);
int  ide_atapi_read_sector(int drive_idx, u32 lba, u8* buffer);
int  ide_write_sectors(int drive_idx, u32 lba, u8 count, const u8* buffer);
int  ide_read_partitions(int drive_idx, struct MbrPartition* parts, int max_parts);
int  ide_write_mbr_partition(int drive_idx, u32 start_lba, u32 sector_count, u8 type);
int  ide_format_fat32(int drive_idx, u32 start_lba, u32 sector_count, const char* label);
int  ide_install_bootloader(int src_drive, int dst_drive, u32 part_start_lba, u32 part_sectors);
int  ide_populate_fat32_files(int src_drive, int dst_drive, u32 dst_start_lba);
int  ide_install_system(int src_drive, int dst_drive, u32 part_start_lba, u32 part_sectors);
int  ide_install_files_from_memory(int dst_drv, u32 dst_start_lba);

/* ---- BrickOS persistent config sector (LBA 2047 on drive 0) ---- */
/* Magic: spells "BrOSCfg!" */
#define BRICKOS_CFG_MAGIC  0x42724F53UL
#define BRICKOS_CFG_LBA    2047
#define BRICKOS_CFG_DRIVE  0

struct BrickOSConfig {
    u32 magic;             /* BRICKOS_CFG_MAGIC */
    u32 magic2;            /* 0x43666721 "Cfg!" */
    u32 oobe_done;         /* 1 = first-run complete */
    u32 desktop_color;
    char user_name[32];
    char computer_name[32];
    char password[32];     /* stored as plaintext (simple OS, no security claim) */
    u32 resolution;        /* 0=800x600 1=1024x768 2=1280x960 3=640x480 */
    char wallpaper_name[48];
    u32 wallpaper_dir;
    u8   reserved[332];    /* pad to 512 bytes */
};

int  brickos_save_config(const struct BrickOSConfig* cfg);
int  brickos_load_config(struct BrickOSConfig* cfg);

#ifdef __cplusplus
}
#endif

#endif /* DRV_IDE_H */
