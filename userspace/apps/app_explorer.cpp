#include "../../kernel/core/string.h"
#include "../../kernel/drivers/drv_ide.h"
#include "../../kernel/drivers/fat.h"
#include "../../kernel/gui/wm.h"
#include "app_explorer.hpp"
#include "app_recyclebin.hpp"

static int expl_sel_idx = -1;
static int expl_last_idx = -1;
static u32 expl_last_t = 0;
int expl_drive = 0; /* 0 = C:, 1 = D:, 2 = E:, ... (CD #expl_drive-1) */

int expl_dir_clust = 0;
int expl_renaming = -1;
static char expl_ren_buf[48] = "";
static char expl_ren_orig[48] = "";
static int  expl_ren_len = 0;
static int expl_path_clusts[8];
static char expl_path_names[8][48];
static int expl_path_depth = 0;

void explorer_start_rename(int idx) {
    u8* e = 0;
    if (!fat_get_entry_name_in(expl_dir_clust, idx, expl_ren_orig, 48, &e) || !e) return;
    my_strcpy(expl_ren_buf, expl_ren_orig);
    expl_ren_len = (int)my_strlen(expl_ren_buf);
    expl_renaming = idx;
    expl_sel_idx = idx;
}

void explorer_start_rename_by_name(const char* name) {
    for (int i = 0; ; i++) {
        char nm[48];
        u8* e = 0;
        if (!fat_get_entry_name_in(expl_dir_clust, i, nm, 48, &e)) break;
        if (my_strcmp(nm, name) == 0) {
            explorer_start_rename(i);
            return;
        }
    }
}

void explorer_commit_rename(void) {
    if (expl_renaming < 0) return;
    if (expl_ren_buf[0]) {
        fat_rename_in(expl_dir_clust, expl_ren_orig, expl_ren_buf);
    }
    expl_renaming = -1;
}

void explorer_reset_root(void) {
    expl_dir_clust = 0;
    expl_path_depth = 0;
    expl_sel_idx = -1;
    expl_last_idx = -1;
}

void explorer_enter_dir(int cl, const char* name) {
    if (expl_path_depth < 8) {
        expl_path_clusts[expl_path_depth] = expl_dir_clust;
        my_strcpy(expl_path_names[expl_path_depth], name);
        expl_path_depth++;
    }
    expl_dir_clust = cl;
    expl_sel_idx = -1;
    expl_last_idx = -1;
}

static int explorer_go_up(void) {
    if (expl_path_depth > 0) {
        expl_path_depth--;
        expl_dir_clust = expl_path_clusts[expl_path_depth];
        expl_sel_idx = -1;
        expl_last_idx = -1;
        return 1;
    }
    return 0;
}

void explorer_format_83_name(const u8* e, char* out) {
    int ni = 0;
    for (int j = 0; j < 8 && e[j] != ' '; j++) out[ni++] = e[j];
    int has_ext = (e[8] != ' ' || e[9] != ' ' || e[10] != ' ');
    if (has_ext) {
        out[ni++] = '.';
        for (int j = 8; j < 11 && e[j] != ' '; j++) out[ni++] = e[j];
    }
    out[ni] = 0;
}

u8* explorer_get_c_entry(int dir_clust, int target_idx) {
    if (!ramdisk || target_idx < 0) return 0;
    int cnt = 0;
    if (dir_clust <= 0) {
        u8* root = ramdisk + root_sect * 512;
        for (int i = 0; i < root_cnt; i++) {
            u8* e = root + i * 32;
            if (e[0] == 0) break;
            if ((u8)e[0] == 0xE5 || e[11] == 0x0F || e[0] == '.') continue;
            if (cnt == target_idx) return e;
            cnt++;
        }
        return 0;
    }
    int end_mark = is_fat16 ? 0xFFF8 : 0xFF8;
    int cl = dir_clust;
    while (cl >= 2 && cl < end_mark) {
        int s = data_sect + cl - 2;
        if (s >= total_sectors) break;
        u8* dir = ramdisk + s * 512;
        for (int i = 0; i < 16; i++) {
            u8* e = dir + i * 32;
            if (e[0] == 0) return 0;
            if ((u8)e[0] == 0xE5 || e[11] == 0x0F || e[0] == '.') continue;
            if (cnt == target_idx) return e;
            cnt++;
        }
        cl = fat_get(cl);
    }
    return 0;
}

/* CD-ROM files list (fallback for the boot CD when ISO9660 scan fails) */
struct CdFile {
    const char* name;
    u32 size;
    const char* type;
    int is_bin;
    int is_inf;
    int is_txt;
};

static const struct CdFile cd_files[] = {
    {"SETUP.EXE",    49152,  "Setup Program", 1, 0, 0},
    {"README.TXT",   1240,   "Text File",     0, 0, 1},
    {"AUTORUN.INF",  68,     "INF Driver",    0, 1, 0},
    {"KERNEL.ELF",   320216, "Binary",        1, 0, 0},
    {"RAMDISK.IMG",  147456, "Binary",        1, 0, 0},
    {"GRUB.CFG",     268,    "Text File",     0, 0, 1}
};
static const int num_cd_files = 6;

/* Real ISO9660 filesystem support - one volume per attached ATAPI drive */
struct IsoFileEntry {
    char name[32];
    u32 size;
    u32 lba;
    u8 is_dir;
    char type[24];
};

#define MAX_ISO_FILES 64

struct IsoVolume {
    int  drive_idx;              /* ide_drives[] slot, -1 = unknown/unreadable */
    int  scanned;                /* at least one scan attempt done */
    int  loaded;                 /* root directory parsed OK */
    int  has_disc;               /* a CD001 volume descriptor was found */
    char label[32];              /* ISO9660 volume identifier */
    struct IsoFileEntry files[MAX_ISO_FILES];
    int  file_count;
    u32  last_scan_tick;
};

static struct IsoVolume iso_vols[IDE_MAX_DRIVES];
static int iso_vol_count = 0;

static int use_cd_fallback(struct IsoVolume* vol) {
    extern int iso_boot_mode;
    if (vol && vol->loaded) return 0;
    return (iso_boot_mode && (!vol || vol->drive_idx < 0));
}

/* Volume of the drive currently open in the file list (0 = none, C: view) */
static struct IsoVolume* cur_vol(void) {
    if (expl_drive < 1 || expl_drive > iso_vol_count) return 0;
    return &iso_vols[expl_drive - 1];
}

/* Drive letter of the currently open drive ('C', 'D', 'E', ...) */
static char cur_letter(void) {
    if (expl_drive <= 0) return 'C';
    return (char)('D' + (expl_drive - 1));
}

static int iso9660_read_file(int cd_idx, u32 lba, u32 size, u8* out_buf, u32 max_len) {
    if (cd_idx < 0) return -1;
    static u8 sec_buf[2048];
    u32 total_sec = (size + 2047) / 2048;
    u32 read_bytes = 0;
    for (u32 s = 0; s < total_sec; s++) {
        if (ide_atapi_read_sector(cd_idx, lba + s, sec_buf) != 0) return -1;
        u32 chunk = size - read_bytes;
        if (chunk > 2048) chunk = 2048;
        if (read_bytes + chunk > max_len) chunk = max_len - read_bytes;
        my_memcpy(out_buf + read_bytes, sec_buf, chunk);
        read_bytes += chunk;
        if (read_bytes >= max_len || read_bytes >= size) break;
    }
    return (int)read_bytes;
}

/* Parse the root directory of one ISO9660 volume into v->files[] */
static void iso9660_scan_vol(struct IsoVolume* v) {
    if (!v) return;
    if (v->scanned && ticks - v->last_scan_tick < 50) return;
    v->scanned = 1;
    v->last_scan_tick = ticks;
    v->loaded = 0;
    v->has_disc = 0;
    v->file_count = 0;
    v->label[0] = 0;

    int cd_idx = v->drive_idx;
    if (cd_idx < 0) return;

    static u8 sec_buf[2048];

    /* Walk the Volume Descriptor Set starting at LBA 16.
     * Bootable ISOs put the El Torito boot record at 16 and the PVD at 17,
     * so a single fixed read at 16 is not enough. */
    u32 pvd_lba = 0;
    for (u32 lba = 16; lba < 48; lba++) {
        if (ide_atapi_read_sector(cd_idx, lba, sec_buf) != 0) {
            /* Nothing readable at all -> no disc in this drive */
            return;
        }
        if (sec_buf[1] != 'C' || sec_buf[2] != 'D' ||
            sec_buf[3] != '0' || sec_buf[4] != '0' || sec_buf[5] != '1') {
            return; /* not an ISO9660 disc */
        }
        if (sec_buf[0] == 255) break;      /* volume descriptor terminator */
        if (sec_buf[0] == 1) { pvd_lba = lba; break; } /* Primary Volume Descriptor */
        /* 0 = El Torito boot record, 2 = supplementary, 3 = partition, ... */
    }
    if (pvd_lba == 0) return;
    if (ide_atapi_read_sector(cd_idx, pvd_lba, sec_buf) != 0) return;

    v->has_disc = 1;

    /* Read Volume Identifier at offset 40 (32 chars) */
    int vl = 0;
    for (int i = 0; i < 32; i++) {
        char c = (char)sec_buf[40 + i];
        if (c >= 32 && c <= 126) v->label[vl++] = c;
    }
    while (vl > 0 && v->label[vl - 1] == ' ') vl--;
    v->label[vl] = 0;

    /* Root directory record at offset 156 of PVD */
    u8 root_dr_len = sec_buf[156];
    if (root_dr_len < 33) return;

    u32 root_lba = *(u32*)&sec_buf[156 + 2];
    u32 root_size = *(u32*)&sec_buf[156 + 10];
    if (root_size == 0) return;

    u32 dir_sec_count = (root_size + 2047) / 2048;
    if (dir_sec_count > 16) dir_sec_count = 16;

    for (u32 s = 0; s < dir_sec_count; s++) {
        if (ide_atapi_read_sector(cd_idx, root_lba + s, sec_buf) != 0) break;
        u32 off = 0;
        while (off < 2048 && v->file_count < MAX_ISO_FILES) {
            u8 dr_len = sec_buf[off];
            if (dr_len == 0) break; /* Zero padding at end of sector */
            if (off + dr_len > 2048) break;

            u32 entry_lba = *(u32*)&sec_buf[off + 2];
            u32 entry_size = *(u32*)&sec_buf[off + 10];
            u8 flags = sec_buf[off + 25];
            u8 name_len = sec_buf[off + 32];

            /* Skip '.' (\x00) and '..' (\x01) */
            if (name_len == 1 && (sec_buf[off + 33] == 0 || sec_buf[off + 33] == 1)) {
                off += dr_len;
                continue;
            }

            char fname[32];
            int flen = 0;
            for (int i = 0; i < name_len && flen < 31; i++) {
                char c = (char)sec_buf[off + 33 + i];
                if (c == ';') break; /* Strip ';1' revision tag */
                fname[flen++] = c;
            }
            if (flen > 0 && fname[flen - 1] == '.') flen--;
            fname[flen] = 0;

            if (flen > 0) {
                struct IsoFileEntry* fe = &v->files[v->file_count++];
                my_strcpy(fe->name, fname);
                fe->size = entry_size;
                fe->lba = entry_lba;
                fe->is_dir = (flags & 2) ? 1 : 0;
                if (fe->is_dir) {
                    my_strcpy(fe->type, "File Folder");
                } else {
                    const char* ext = 0;
                    for (int k = flen - 1; k >= 0; k--) {
                        if (fname[k] == '.') { ext = &fname[k]; break; }
                    }
                    if (!ext) my_strcpy(fe->type, "File");
                    else if (!my_strcmp(ext, ".TXT")) my_strcpy(fe->type, "Text Document");
                    else if (!my_strcmp(ext, ".INF")) my_strcpy(fe->type, "Setup Information");
                    else if (!my_strcmp(ext, ".EXE") || !my_strcmp(ext, ".COM")) my_strcpy(fe->type, "Application");
                    else if (!my_strcmp(ext, ".BMP")) my_strcpy(fe->type, "Bitmap Image");
                    else if (!my_strcmp(ext, ".CFG") || !my_strcmp(ext, ".INI")) my_strcpy(fe->type, "Configuration");
                    else if (!my_strcmp(ext, ".BIN") || !my_strcmp(ext, ".IMG") || !my_strcmp(ext, ".ELF") || !my_strcmp(ext, ".ISO")) my_strcpy(fe->type, "Binary File");
                    else my_strcpy(fe->type, "File");
                }
            }
            off += dr_len;
        }
    }

    v->loaded = 1;
}

/* Rebuild the CD volume list from the IDE scan and refresh every volume. */
static void iso9660_scan_all(void) {
    extern int iso_boot_mode;

    int n = ide_get_cdrom_count();
    if (n == 0 && iso_boot_mode) n = 1; /* boot CD not enumerated: keep slot */
    if (n > IDE_MAX_DRIVES) n = IDE_MAX_DRIVES;

    for (int i = 0; i < n; i++) {
        int idx = ide_get_cdrom_index(i);
        if (idx < 0 && iso_boot_mode) idx = -1; /* unknown, use fallback list */
        if (iso_vols[i].drive_idx != idx) {
            /* Different disc/drive: force a full re-scan */
            my_memset(&iso_vols[i], 0, sizeof(struct IsoVolume));
            iso_vols[i].drive_idx = idx;
            iso_vols[i].last_scan_tick = 0;
        }
        iso9660_scan_vol(&iso_vols[i]);
    }
    iso_vol_count = n;

    /* If the currently open drive disappeared, fall back to C: */
    if (expl_drive > iso_vol_count) expl_drive = 0;
}

static const char cd_readme_text[] =
    "=========================================\r\n"
    "  BrickOS 3.0 Installation Disc (D:)\r\n"
    "=========================================\r\n\r\n"
    "Welcome to BrickOS 3.0!\r\n"
    "Build: 2026112715\r\n"
    "Architecture: x86 32-bit Protected Mode\r\n\r\n"
    "To install BrickOS onto your hard disk,\r\n"
    "run SETUP.EXE from this disc.\r\n\r\n"
    "Included Tools & Utilities:\r\n"
    "- Notepad, Paint, Calculator\r\n"
    "- Terminal (cmd.exe)\r\n"
    "- Task Manager & Control Panel\r\n"
    "- Image Viewer & File Manager\r\n";

static const char cd_autorun_text[] =
    "[autorun]\r\n"
    "open=SETUP.EXE\r\n"
    "icon=SETUP.EXE,0\r\n"
    "label=BrickOS 3.0 Setup CD\r\n";

static const char cd_grub_text[] =
    "set timeout=0\r\n"
    "set default=0\r\n\r\n"
    "menuentry \"BrickOS\" {\r\n"
    "    search --set=root --file /boot/kernel.elf\r\n"
    "    multiboot /boot/kernel.elf\r\n"
    "    module /boot/ramdisk.img\r\n"
    "    boot\r\n"
    "}\r\n";

/* ------------------------------------------------------------------ */
/* Icons                                                               */
/* ------------------------------------------------------------------ */

static void draw_icon_hdd(int x, int y) {
    gui_rect(x + 4, y + 2, 40, 22, 0xC8C8C8);
    gui_hline(x + 4, y + 2, 40, 0xFFFFFF);
    gui_vline(x + 4, y + 2, 22, 0xFFFFFF);
    gui_hline(x + 4, y + 23, 40, 0x606060);
    gui_vline(x + 43, y + 2, 22, 0x606060);

    gui_pixel(x + 6,  y + 4,  0x505050);
    gui_pixel(x + 41, y + 4,  0x505050);
    gui_pixel(x + 6,  y + 21, 0x505050);
    gui_pixel(x + 41, y + 21, 0x505050);

    int cx = x + 24, cy = y + 12;
    for (int dy = -8; dy <= 8; dy++) {
        for (int dx = -8; dx <= 8; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= 64) {
                u32 col = 0xC0C0C0;
                if (d2 > 49) col = 0x909090;
                else if (d2 <= 4) col = 0x404040;
                else if (dx > 0 && dy < 0) col = 0xE0E0E0;
                else if (dx < 0 && dy > 0) col = 0xA8A8A8;
                gui_pixel(cx + dx, cy + dy, col);
            }
        }
    }
    gui_pixel(cx, cy, 0xFFFFFF);

    gui_rect(x + 10, y + 17, 3, 3, 0x606060);
    gui_pixel(x + 13, y + 16, 0x404040);
    gui_pixel(x + 14, y + 15, 0x404040);
    gui_pixel(x + 15, y + 14, 0x404040);
    gui_pixel(x + 16, y + 13, 0x202020);

    gui_rect(x + 4, y + 24, 40, 10, 0x787878);
    gui_hline(x + 4, y + 24, 40, 0xA0A0A0);
    gui_vline(x + 4, y + 24, 10, 0xA0A0A0);
    gui_hline(x + 4, y + 33, 40, 0x303030);
    gui_vline(x + 43, y + 24, 10, 0x303030);

    gui_rect(x + 16, y + 27, 24, 3, 0x202020);
    gui_hline(x + 16, y + 27, 24, 0x101010);

    gui_rect(x + 8, y + 27, 4, 3, 0x00FF00);
    gui_pixel(x + 9, y + 28, 0xCCFFCC);
}

static void draw_icon_cd(int x, int y) {
    int cx = x + 24, cy = y + 13;
    for (int dy = -12; dy <= 12; dy++) {
        for (int dx = -12; dx <= 12; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= 144) {
                u32 col = 0xE0E0E0;
                if (d2 > 121) col = 0x888888;
                else if (d2 <= 6) col = 0x303030;
                else if (d2 <= 20) col = 0xB0B8C8;
                else if (dx > 0 && dy < 0 && dx + dy < 4 && dx + dy > -4) col = 0x80D8FF;
                else if (dx < 0 && dy > 0 && dx + dy < 4 && dx + dy > -4) col = 0xE0A0FF;
                else if (dx * dy > 0) col = 0xF5F5F5;
                gui_pixel(cx + dx, cy + dy, col);
            }
        }
    }
    gui_pixel(cx, cy, 0x101010);

    gui_rect(x + 4, y + 24, 40, 10, 0xD0D0D0);
    gui_hline(x + 4, y + 24, 40, 0xFFFFFF);
    gui_vline(x + 4, y + 24, 10, 0xFFFFFF);
    gui_hline(x + 4, y + 33, 40, 0x606060);
    gui_vline(x + 43, y + 24, 10, 0x606060);

    gui_hline(x + 7, y + 26, 34, 0x808080);
    gui_hline(x + 7, y + 27, 34, 0xFFFFFF);

    gui_pixel(x + 8, y + 30, 0x000000);
    gui_pixel(x + 9, y + 30, 0x000000);
    gui_rect(x + 13, y + 29, 4, 3, 0xA0A0A0);

    gui_rect(x + 23, y + 29, 4, 2, 0x00FF00);
    gui_pixel(x + 24, y + 29, 0xCCFFCC);

    gui_rect(x + 31, y + 28, 8, 4, 0xC0C0C0);
    gui_hline(x + 31, y + 28, 8, 0xFFFFFF);
    gui_vline(x + 31, y + 28, 4, 0xFFFFFF);
    gui_hline(x + 31, y + 31, 8, 0x606060);
    gui_vline(x + 38, y + 28, 4, 0x606060);
}

static void draw_icon_cd_empty(int x, int y) {
    gui_rect(x + 4, y + 8, 40, 26, 0xD0D0D0);
    gui_hline(x + 4, y + 8, 40, 0xFFFFFF);
    gui_vline(x + 4, y + 8, 26, 0xFFFFFF);
    gui_hline(x + 4, y + 33, 40, 0x606060);
    gui_vline(x + 43, y + 8, 26, 0x606060);

    gui_hline(x + 7, y + 14, 34, 0x808080);
    gui_hline(x + 7, y + 15, 34, 0xFFFFFF);

    gui_rect(x + 7, y + 18, 24, 7, 0xA0A0A0);
    gui_print("CD", x + 10, y + 19, 0x606060);

    gui_pixel(x + 8, y + 28, 0x000000);
    gui_pixel(x + 9, y + 28, 0x000000);
    gui_rect(x + 13, y + 27, 4, 3, 0xA0A0A0);

    gui_rect(x + 23, y + 27, 4, 2, 0xA0A0A0);

    gui_rect(x + 31, y + 26, 8, 4, 0xC0C0C0);
    gui_hline(x + 31, y + 26, 8, 0xFFFFFF);
    gui_vline(x + 31, y + 26, 4, 0xFFFFFF);
    gui_hline(x + 31, y + 29, 8, 0x606060);
    gui_vline(x + 38, y + 26, 4, 0x606060);
}

/* ------------------------------------------------------------------ */
/* Drive detection helper                                               */
/* ------------------------------------------------------------------ */

struct DriveEntry {
    int  is_cd;      /* 0 = HDD (C:), 1 = CD-ROM (D:, E:, ...) */
    int  vol_idx;    /* index into iso_vols[] for CD entries */
    int  has_disc;   /* CD only: a readable disc is inserted */
    char label[44];
    char type[24];
    char size[20];
};

#define MAX_DRIVE_ENTRIES (IDE_MAX_DRIVES + 1)
static struct DriveEntry drive_entries[MAX_DRIVE_ENTRIES];
static int drive_entry_count = 0;

static void build_drive_entries(void) {
    extern int iso_boot_mode;
    drive_entry_count = 0;

    /* Make sure every attached CD has a parsed ISO9660 volume */
    iso9660_scan_all();

    /* ---- HDD (C:) ---- */
    struct IdeDrive* hdd = ide_get_drive(0);
    if ((hdd && hdd->present && !hdd->is_cdrom) || !iso_boot_mode) {
        struct DriveEntry* e = &drive_entries[drive_entry_count++];
        e->is_cd = 0;
        e->vol_idx = -1;

        struct MbrPartition parts[4];
        int nparts = ide_read_partitions(0, parts, 4);
        u32 check_lba = (nparts > 0 && parts[0].start_lba > 0) ? parts[0].start_lba : 2048;

        char part_label[16] = "";
        int hdd_formatted = !iso_boot_mode ? 1 : 0;
        static u8 sec_buf[512];
        if (ide_read_sectors(0, check_lba, 1, sec_buf) == 0) {
            if (sec_buf[82] == 'F' && sec_buf[83] == 'A' && sec_buf[84] == 'T') {
                hdd_formatted = 1;
                int ni = 0;
                for (int i = 0; i < 11; i++) {
                    char c = (char)sec_buf[71 + i];
                    if (c >= 32 && c <= 126) part_label[ni++] = c;
                }
                while (ni > 0 && part_label[ni-1] == ' ') ni--;
                part_label[ni] = 0;
            } else if (sec_buf[54] == 'F' && sec_buf[55] == 'A' && sec_buf[56] == 'T') {
                hdd_formatted = 1;
            }
        }
        e->has_disc = hdd_formatted;

        if (hdd_formatted) {
            if (!part_label[0]) my_strcpy(part_label, "BRICKOS_SYS");
            my_strcpy(e->label, part_label);
            my_strcat(e->label, " (C:)");
            my_strcpy(e->type, "Local Disk (FAT32)");
        } else {
            my_strcpy(e->label, "Local Disk (C:)");
            my_strcpy(e->type, "Unformatted / Empty");
        }

        u32 size_mb = 64;
        if (nparts > 0 && parts[0].size_mb > 0)
            size_mb = parts[0].size_mb;
        else if (hdd && hdd->size_mb > 0)
            size_mb = hdd->size_mb;

        itoa(e->size, size_mb);
        my_strcat(e->size, " MB");
    }

    /* ---- CD-ROM drives (D:, E:, ...) : one entry per attached drive ---- */
    int n_cd = iso_vol_count;
    if (n_cd == 0 && iso_boot_mode) n_cd = 1; /* always show the boot CD */
    if (n_cd > IDE_MAX_DRIVES) n_cd = IDE_MAX_DRIVES;

    for (int i = 0; i < n_cd && drive_entry_count < MAX_DRIVE_ENTRIES; i++) {
        struct DriveEntry* e = &drive_entries[drive_entry_count++];
        e->is_cd = 1;
        e->vol_idx = i;
        e->label[0] = 0;
        e->type[0] = 0;
        e->size[0] = 0;

        char letter[8];
        letter[0] = (char)('D' + i);
        letter[1] = ':';
        letter[2] = 0;

        struct IsoVolume* v = (i < iso_vol_count) ? &iso_vols[i] : 0;
        struct IdeDrive* cddrv = 0;
        if (v && v->drive_idx >= 0) cddrv = ide_get_drive(v->drive_idx);

        e->has_disc = (v && (v->loaded || v->has_disc)) || iso_boot_mode;

        if (e->has_disc) {
            if (v && v->loaded && v->label[0]) {
                my_strcpy(e->label, v->label);
            } else if (cddrv && cddrv->model[0]) {
                my_strcpy(e->label, cddrv->model);
            } else {
                my_strcpy(e->label, "BRICKOS_CD");
            }
            my_strcat(e->label, " (");
            my_strcat(e->label, letter);
            my_strcat(e->label, ")");
            my_strcpy(e->type, "CD-ROM Disc");
            my_strcpy(e->size, "700 MB");
        } else {
            my_strcpy(e->label, "CD-ROM Drive (");
            my_strcat(e->label, letter);
            my_strcat(e->label, ")");
            my_strcpy(e->type, "CD-ROM Drive");
            my_strcpy(e->size, "No Disc");
        }
    }

    /* No ATAPI drive enumerated at all: still show a placeholder D: slot */
    if (drive_entry_count == 0 && iso_boot_mode) {
        struct DriveEntry* e = &drive_entries[drive_entry_count++];
        e->is_cd = 1;
        e->vol_idx = -1;
        e->has_disc = 1;
        my_strcpy(e->label, "BRICKOS_CD (D:)");
        my_strcpy(e->type, "CD-ROM Disc");
        my_strcpy(e->size, "700 MB");
    }
}

/* Map a Y coordinate in the My Computer view to a drive entry index, or -1 */
static int drive_entry_at(int px, int py0, int cw, int mx, int my) {
    (void)px; (void)cw;
    int cur_y = py0 + 44;
    for (int i = 0; i < drive_entry_count; i++) {
        if (mx >= px + 20 && mx < px + 264 && my >= cur_y - 4 && my < cur_y + 54)
            return i;
        cur_y += 66;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* draw_explorer                                                        */
/* ------------------------------------------------------------------ */

void draw_explorer(struct Window* w) {
    int px = win_client_x(w), py0 = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    build_drive_entries();
    int n_drives = drive_entry_count;

    /* Toolbar background */
    gui_rect(px, py0, cw, 16, 0xC0C0C0);

    if (w->app_state == 0) {
        /* ================= MY COMPUTER VIEW ================= */
        gui_print("My Computer", px + 4, py0, 0x000000);
        gui_rect(px, py0 + 18, cw, 14, 0xFFFFFF);
        gui_print("Address: My Computer", px + 4, py0 + 18, 0x000080);

        gui_rect(px, py0 + 33, cw, ch - 47, 0xFFFFFF);

        int cur_y = py0 + 44;
        for (int i = 0; i < drive_entry_count; i++) {
            struct DriveEntry* e = &drive_entries[i];
            int dx = px + 24;
            if (e->is_cd) {
                if (e->has_disc) draw_icon_cd(dx, cur_y);
                else             draw_icon_cd_empty(dx, cur_y);
            } else {
                draw_icon_hdd(dx, cur_y);
            }
            int tx = dx + 56;
            gui_print(e->label, tx, cur_y + 2,  0x000080);
            gui_print(e->type,  tx, cur_y + 18, 0x606060);
            gui_print(e->size,  tx, cur_y + 32, 0x222222);
            cur_y += 66;
        }

        /* Status bar */
        gui_rect(px, py0 + ch - 14, cw, 14, 0xC0C0C0);
        gui_hline(px, py0 + ch - 15, cw, 0x808080);
        char nobj[4]; itoa(nobj, (u32)n_drives);
        gui_print(nobj, px + 6, py0 + ch - 13, 0x000000);
        gui_print(" object(s)", px + 6 + gui_str_width(nobj), py0 + ch - 13, 0x000000);

        if (clipboard_has_file()) {
            gui_print("Clipboard: ", px + cw - 180, py0 + ch - 13, 0x606060);
            gui_print(clipboard_is_cut() ? "[CUT] " : "[COPY] ", px + cw - 120, py0 + ch - 13, clipboard_is_cut() ? 0x880000 : 0x006600);
            gui_print_clipped(clipboard_get_name(), px + cw - 70, py0 + ch - 13, 0x000080, px + cw - 4);
        }

    } else {
        /* ================= FILE LIST VIEW ================= */
        gui_btn(px, py0, 32, 16, "<-", 0);
        gui_rect(px + 34, py0, cw - 34, 16, 0xFFFFFF);
        char addr[64];
        my_strcpy(addr, "Address: ");
        char drive_str[4];
        drive_str[0] = cur_letter();
        drive_str[1] = ':';
        drive_str[2] = '\\';
        drive_str[3] = 0;
        my_strcat(addr, drive_str);
        if (expl_drive == 0) {
            for (int d = 0; d < expl_path_depth; d++) {
                my_strcat(addr, expl_path_names[d]);
                my_strcat(addr, "\\");
            }
        }
        gui_print_clipped(addr, px + 38, py0, 0x000080, px + cw - 4);

        int hy = py0 + 18;
        gui_rect(px, hy, cw, 14, 0xC0C0C0);
        int col_nm = px + 20, col_sz = px + 180, col_ty = px + 270;
        gui_print("Name", col_nm, hy + 1, 0x000000);
        gui_print("Size", col_sz, hy + 1, 0x000000);
        gui_print("Type", col_ty, hy + 1, 0x000000);

        int fy = hy + 16, count = 0;
        const char* cname = clipboard_get_name();
        int is_cut = clipboard_is_cut();

        if (expl_drive == 0) {
            if (drive_entry_count > 0 && !drive_entries[0].is_cd && !drive_entries[0].has_disc) {
                gui_print("This disk is empty / unformatted.", px + 10, fy + 8, 0x606060);
                gui_print("Run BrickOS Setup to format and install.", px + 10, fy + 26, 0x606060);
            } else {
            /* List files & folders from ramdisk / FAT (C:\) */
            for (int i = 0; ; i++) {
                u8* e = explorer_get_c_entry(expl_dir_clust, i);
                if (!e) break;

                int sel = (count == expl_sel_idx);
                if (sel) gui_rect(px, fy, cw, 16, 0x000080);
                else if (count & 1) gui_rect(px, fy, cw, 16, 0xEEEEFF);

                int is_dir = (e[11] & 0x10) != 0;
                int is_txt = !is_dir && (e[8] == 'T' && e[9] == 'X' && e[10] == 'T');
                int is_inf = !is_dir && (e[8] == 'I' && e[9] == 'N' && e[10] == 'F');
                int is_bin = !is_dir && (e[8] == 'B' && e[9] == 'I' && e[10] == 'N');
                int is_bmp = !is_dir && ((e[8] == 'B' && e[9] == 'M' && e[10] == 'P') ||
                                         (e[8] == 'P' && e[9] == 'N' && e[10] == 'G') ||
                                         (e[8] == 'J' && e[9] == 'P' && (e[10] == 'G' || e[10] == 'E')));

                int ix = px + 2, iy = fy + 2;
                if (is_dir) {
                    /* Folder icon (12x12) */
                    gui_rect(ix + 1, iy + 1, 5, 2, 0xD0A000);
                    gui_rect(ix + 1, iy + 3, 11, 8, 0xFFD040);
                    gui_hline(ix + 1, iy + 3, 11, 0xFFE880);
                    gui_hline(ix + 1, iy + 10, 11, 0xA07000);
                    gui_vline(ix + 11, iy + 3, 8, 0xA07000);
                } else {
                    gui_rect(ix, iy, 12, 12, 0xFFFFFF);
                    gui_hline(ix, iy, 12, 0x808080); gui_vline(ix, iy, 12, 0x808080);
                    gui_hline(ix, iy + 11, 12, 0x808080); gui_vline(ix + 11, iy, 12, 0x808080);
                    gui_rect(ix + 8, iy, 4, 4, 0xC0C0C0);
                    gui_pixel(ix + 8, iy, 0x808080); gui_pixel(ix + 11, iy + 3, 0x808080);

                    if (is_txt) {
                        gui_hline(ix + 2, iy + 4, 7, 0x0000AA);
                        gui_hline(ix + 2, iy + 6, 7, 0x0000AA);
                        gui_hline(ix + 2, iy + 8, 5, 0x0000AA);
                    } else if (is_inf) {
                        gui_rect(ix + 3, iy + 3, 6, 7, 0xFF8000);
                    } else if (is_bin) {
                        gui_rect(ix + 2, iy + 3, 8, 6, 0x404040);
                        gui_print("EXE", ix + 1, iy + 3, 0x00FF00);
                    } else if (is_bmp) {
                        gui_rect(ix + 2, iy + 3, 8, 7, 0xFFFF00);
                        gui_pixel(ix + 4, iy + 5, 0xFF0000);
                        gui_pixel(ix + 7, iy + 5, 0x00AA00);
                        gui_pixel(ix + 6, iy + 7, 0x0000FF);
                    }
                }

                char nm[48];
                if (!fat_get_entry_name_in(expl_dir_clust, count, nm, 48, 0)) {
                    explorer_format_83_name(e, nm);
                }

                u32 txt_col = sel ? 0xFFFFFF : 0x000000;
                if (count == expl_renaming) {
                    int rbx = col_nm - 2, rbw = col_sz - col_nm - 2;
                    gui_rect(rbx, fy, rbw, 15, 0xFFFFFF);
                    gui_hline(rbx, fy, rbw, 0x000000); gui_vline(rbx, fy, 15, 0x000000);
                    gui_hline(rbx, fy + 14, rbw, 0x000000); gui_vline(rbx + rbw - 1, fy, 15, 0x000000);
                    gui_print_clipped(expl_ren_buf, col_nm, fy + 1, 0x000000, rbx + rbw - 4);
                    if ((ticks / 35) & 1) {
                        int cx_r = col_nm + gui_str_width(expl_ren_buf);
                        if (cx_r < rbx + rbw - 2) gui_vline(cx_r, fy + 2, 11, 0x000000);
                    }
                } else {
                    if (is_cut && my_strcmp(cname, nm) == 0 && !sel)
                        txt_col = 0xA0A0A0; /* greyed out when cut */
                    gui_print_clipped(nm, col_nm, fy + 1, txt_col, col_sz - 4);
                }

                if (is_dir) {
                    gui_print("<DIR>", col_sz, fy + 1, txt_col);
                    gui_print("Folder", col_ty, fy + 1, txt_col);
                } else {
                    u32 sz = e[28] | (e[29] << 8) | (e[30] << 16) | (e[31] << 24);
                    char szb[16]; format_size(szb, sz);
                    gui_print(szb, col_sz, fy + 1, txt_col);

                    const char* ty = "Data";
                    if (is_txt) ty = "Text File";
                    else if (is_inf) ty = "INF Driver";
                    else if (is_bin) ty = "Binary";
                    else if (is_bmp) ty = "Bitmap";
                    gui_print(ty, col_ty, fy + 1, txt_col);
                }

                fy += 16;
                count++;
                if (fy > py0 + ch - 20) break;
            }
            }
        } else {
            /* List files from the currently open CD-ROM (D:\, E:\, ...) */
            struct IsoVolume* vol = cur_vol();
            int use_iso = (vol && vol->loaded);
            int fb_cd = use_cd_fallback(vol);
            int n_cd = use_iso ? vol->file_count : (fb_cd ? num_cd_files : 0);
            if (n_cd == 0) {
                gui_print("No readable disc in CD-ROM drive.", px + 10, fy + 8, 0x606060);
            }
            for (int i = 0; i < n_cd; i++) {
                int sel = (count == expl_sel_idx);
                if (sel) gui_rect(px, fy, cw, 16, 0x000080);
                else if (count & 1) gui_rect(px, fy, cw, 16, 0xEEEEFF);

                int ix = px + 2, iy = fy + 2;
                gui_rect(ix, iy, 12, 12, 0xFFFFFF);
                gui_hline(ix, iy, 12, 0x808080); gui_vline(ix, iy, 12, 0x808080);
                gui_hline(ix, iy + 11, 12, 0x808080); gui_vline(ix + 11, iy, 12, 0x808080);
                gui_rect(ix + 8, iy, 4, 4, 0xC0C0C0);
                gui_pixel(ix + 8, iy, 0x808080); gui_pixel(ix + 11, iy + 3, 0x808080);

                const char* fname = use_iso ? vol->files[i].name : cd_files[i].name;
                u32 fsize = use_iso ? vol->files[i].size : cd_files[i].size;
                const char* ftype = use_iso ? vol->files[i].type : cd_files[i].type;
                int is_dir = use_iso ? vol->files[i].is_dir : 0;

                if (is_dir) {
                    gui_rect(ix + 2, iy + 3, 8, 7, 0xFFCC00);
                    gui_hline(ix + 2, iy + 2, 4, 0xCC9900);
                } else if (use_iso) {
                    if (!my_strcmp(ftype, "Text Document")) {
                        gui_hline(ix + 2, iy + 4, 7, 0x0000AA);
                        gui_hline(ix + 2, iy + 6, 7, 0x0000AA);
                        gui_hline(ix + 2, iy + 8, 5, 0x0000AA);
                    } else if (!my_strcmp(ftype, "Setup Information")) {
                        gui_rect(ix + 3, iy + 3, 6, 7, 0xFF8000);
                    } else if (!my_strcmp(ftype, "Application") || !my_strcmp(ftype, "Binary File")) {
                        gui_rect(ix + 2, iy + 3, 8, 6, 0x404040);
                        gui_print("EXE", ix + 1, iy + 3, 0x00FF00);
                    } else if (!my_strcmp(ftype, "Bitmap Image")) {
                        gui_rect(ix + 2, iy + 3, 8, 6, 0x208020);
                    }
                } else {
                    if (cd_files[i].is_txt) {
                        gui_hline(ix + 2, iy + 4, 7, 0x0000AA);
                        gui_hline(ix + 2, iy + 6, 7, 0x0000AA);
                        gui_hline(ix + 2, iy + 8, 5, 0x0000AA);
                    } else if (cd_files[i].is_inf) {
                        gui_rect(ix + 3, iy + 3, 6, 7, 0xFF8000);
                    } else if (cd_files[i].is_bin) {
                        gui_rect(ix + 2, iy + 3, 8, 6, 0x404040);
                        gui_print("EXE", ix + 1, iy + 3, 0x00FF00);
                    }
                }

                u32 txt_col = sel ? 0xFFFFFF : 0x000000;
                gui_print_clipped(fname, col_nm, fy + 1, txt_col, col_sz - 4);

                char szb[16];
                if (is_dir) my_strcpy(szb, "<DIR>");
                else format_size(szb, fsize);
                gui_print(szb, col_sz, fy + 1, txt_col);

                gui_print(ftype, col_ty, fy + 1, txt_col);

                fy += 16;
                count++;
                if (fy > py0 + ch - 20) break;
            }
        }

        /* Status bar */
        gui_rect(px, py0 + ch - 14, cw, 14, 0xC0C0C0);
        gui_hline(px, py0 + ch - 15, cw, 0x808080);
        char cb[6]; itoa(cb, (u32)count);
        gui_print(cb, px + 4, py0 + ch - 13, 0x000000);
        gui_print(" files", px + 4 + gui_str_width(cb), py0 + ch - 13, 0x000000);

        if (clipboard_has_file()) {
            gui_print("Clipboard: ", px + cw - 180, py0 + ch - 13, 0x606060);
            gui_print(clipboard_is_cut() ? "[CUT] " : "[COPY] ", px + cw - 120, py0 + ch - 13, clipboard_is_cut() ? 0x880000 : 0x006600);
            gui_print_clipped(clipboard_get_name(), px + cw - 70, py0 + ch - 13, 0x000080, px + cw - 4);
        }
    }
}

static void open_cd_file(int f_idx) {
    struct IsoVolume* vol = cur_vol();

    if (vol && vol->loaded) {
        if (f_idx >= 0 && f_idx < vol->file_count) {
            struct IsoFileEntry* fe = &vol->files[f_idx];
            if (my_strcmp(fe->name, "SETUP.EXE") == 0 || my_strcmp(fe->name, "INSTALL.EXE") == 0) {
                open_app(APP_SETUP);
            } else if (!fe->is_dir) {
                static u8 fbuf[65536];
                int r = iso9660_read_file(vol->drive_idx, fe->lba, fe->size, fbuf, sizeof(fbuf) - 1);
                if (r > 0) {
                    fbuf[r] = 0;
                    fat_write_file(fe->name, fbuf, r);
                    if (!my_strcmp(fe->type, "Bitmap Image")) {
                        open_bmp_viewer(fe->name);
                    } else {
                        open_file_in_notepad(fe->name);
                    }
                }
            }
        }
        return;
    }

    /* Fallback: built-in listing (boot CD with no readable ISO9660) */
    if (!use_cd_fallback(vol)) return;
    if (f_idx >= 0 && f_idx < num_cd_files) {
        if (my_strcmp(cd_files[f_idx].name, "SETUP.EXE") == 0) {
            open_app(APP_SETUP);
        } else if (cd_files[f_idx].is_txt || cd_files[f_idx].is_inf) {
            if (my_strcmp(cd_files[f_idx].name, "README.TXT") == 0) {
                fat_write_file("README.TXT", (const u8*)cd_readme_text, (int)sizeof(cd_readme_text) - 1);
                open_file_in_notepad("README.TXT");
            } else if (my_strcmp(cd_files[f_idx].name, "AUTORUN.INF") == 0) {
                fat_write_file("AUTORUN.INF", (const u8*)cd_autorun_text, (int)sizeof(cd_autorun_text) - 1);
                open_file_in_notepad("AUTORUN.INF");
            } else if (my_strcmp(cd_files[f_idx].name, "GRUB.CFG") == 0) {
                fat_write_file("GRUB.CFG", (const u8*)cd_grub_text, (int)sizeof(cd_grub_text) - 1);
                open_file_in_notepad("GRUB.CFG");
            }
        }
    }
}

static void copy_cd_file(int f_idx) {
    explorer_copy_cd_to_dir(f_idx, expl_dir_clust);
}

int explorer_get_cd_entry_info(int f_idx, char* out_name, u32* out_size, char* out_type, int* out_is_dir) {
    struct IsoVolume* vol = cur_vol();
    if (vol && vol->loaded) {
        if (f_idx < 0 || f_idx >= vol->file_count) return 0;
        struct IsoFileEntry* fe = &vol->files[f_idx];
        if (out_name) my_strcpy(out_name, fe->name);
        if (out_size) *out_size = fe->size;
        if (out_type) my_strcpy(out_type, fe->type);
        if (out_is_dir) *out_is_dir = fe->is_dir;
        return 1;
    }
    if (!use_cd_fallback(vol)) return 0;
    if (f_idx < 0 || f_idx >= num_cd_files) return 0;
    if (out_name) my_strcpy(out_name, cd_files[f_idx].name);
    if (out_size) *out_size = cd_files[f_idx].size;
    if (out_type) my_strcpy(out_type, cd_files[f_idx].type);
    if (out_is_dir) *out_is_dir = 0;
    return 1;
}

void explorer_open_cd_entry(int f_idx) {
    open_cd_file(f_idx);
}

void explorer_copy_cd_to_dir(int f_idx, int dir_clust) {
    struct IsoVolume* vol = cur_vol();

    if (vol && vol->loaded) {
        if (f_idx >= 0 && f_idx < vol->file_count) {
            struct IsoFileEntry* fe = &vol->files[f_idx];
            if (!fe->is_dir) {
                u8* fbuf = (u8*)0x3800000u;
                int max_copy = 16 * 1024 * 1024;
                int r = iso9660_read_file(vol->drive_idx, fe->lba, fe->size, fbuf, max_copy);
                if (r >= 0) {
                    fat_write_file_in(dir_clust, fe->name, fbuf, r);
                    fat_flush_to_hdd();
                }
            }
            clipboard_copy_file(fe->name, 0);
        }
        return;
    }

    if (!use_cd_fallback(vol)) return;
    if (f_idx >= 0 && f_idx < num_cd_files) {
        const char* sname = cd_files[f_idx].name;
        if (my_strcmp(sname, "README.TXT") == 0)
            fat_write_file_in(dir_clust, "README.TXT", (const u8*)cd_readme_text, (int)sizeof(cd_readme_text) - 1);
        else if (my_strcmp(sname, "AUTORUN.INF") == 0)
            fat_write_file_in(dir_clust, "AUTORUN.INF", (const u8*)cd_autorun_text, (int)sizeof(cd_autorun_text) - 1);
        else if (my_strcmp(sname, "GRUB.CFG") == 0)
            fat_write_file_in(dir_clust, "GRUB.CFG", (const u8*)cd_grub_text, (int)sizeof(cd_grub_text) - 1);
        fat_flush_to_hdd();
        clipboard_copy_file(sname, 0);
    }
}

/* ------------------------------------------------------------------ */
/* Click handler                                                        */
/* ------------------------------------------------------------------ */

static void explorer_open_c_entry(u8* e, const char* nm) {
    if (e[11] & 0x10) {
        int cl = e[26] | (e[27] << 8);
        explorer_enter_dir(cl, nm);
        return;
    }
    int is_bin = (e[8]=='B' && e[9]=='I' && e[10]=='N');
    int is_bmp = ((e[8]=='B' && e[9]=='M' && e[10]=='P') ||
                  (e[8]=='P' && e[9]=='N' && e[10]=='G') ||
                  (e[8]=='J' && e[9]=='P' && (e[10]=='G' || e[10]=='E')));
    if (is_bmp) open_bmp_viewer(nm);
    else if (!is_bin) open_file_in_notepad(nm);
}

void explorer_click(struct Window* w, int mx, int my) {
    if (expl_renaming >= 0) explorer_commit_rename();
    int px = win_client_x(w), py0 = win_client_y(w);
    int cw = win_client_w(w);

    if (w->app_state == 0) {
        /* My Computer root view - hit test against the drive list */
        build_drive_entries();
        int idx = drive_entry_at(px, py0, cw, mx, my);
        if (idx >= 0) {
            struct DriveEntry* e = &drive_entries[idx];
            expl_drive = e->is_cd ? (e->vol_idx + 1) : 0;
            if (e->is_cd && e->vol_idx < 0) expl_drive = 1;
            explorer_reset_root();
            w->app_state = 1;
            if (e->is_cd) {
                struct IsoVolume* vol = cur_vol();
                if (vol) { vol->scanned = 0; iso9660_scan_vol(vol); }
            }
            return;
        }

    } else {
        /* In file list view */
        /* Back button */
        if (mx >= px && mx < px + 32 && my >= py0 && my < py0 + 16) {
            if (expl_drive == 0 && explorer_go_up()) return;
            w->app_state = 0;
            expl_sel_idx = -1;
            return;
        }

        int hy = py0 + 18;
        if (my >= hy + 16) {
            int f_idx = (my - (hy + 16)) / 16;
            if (expl_drive == 0) {
                if (drive_entry_count > 0 && !drive_entries[0].is_cd && !drive_entries[0].has_disc) {
                    return;
                }
                u8* e = 0;
                char nm[48];
                if (fat_get_entry_name_in(expl_dir_clust, f_idx, nm, 48, &e) && e) {
                    if (f_idx == expl_last_idx && ticks - expl_last_t < 80) {
                        explorer_open_c_entry(e, nm);
                        expl_sel_idx = -1;
                    } else {
                        expl_sel_idx = f_idx;
                    }
                    expl_last_idx = f_idx;
                    expl_last_t = ticks;
                    return;
                }
            } else {
                /* Drive D:/E:/... (CD) files */
                struct IsoVolume* vol = cur_vol();
                int n_cd = (vol && vol->loaded) ? vol->file_count : (use_cd_fallback(vol) ? num_cd_files : 0);
                if (f_idx >= 0 && f_idx < n_cd) {
                    if (f_idx == expl_last_idx && ticks - expl_last_t < 80) {
                        open_cd_file(f_idx);
                        expl_sel_idx = -1;
                    } else {
                        expl_sel_idx = f_idx;
                    }
                    expl_last_idx = f_idx;
                    expl_last_t = ticks;
                    return;
                }
            }
            expl_sel_idx = -1;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Key handler                                                          */
/* ------------------------------------------------------------------ */

void explorer_key(char c, struct Window* w) {
    if (w->app_state == 0) {
        if (c == '\n') {
            expl_drive = 0;
            explorer_reset_root();
            w->app_state = 1;
        }
        return;
    }

    if (expl_renaming >= 0) {
        if (c == '\n') {
            explorer_commit_rename();
        } else if (c == 27) {
            expl_renaming = -1;
        } else if (c == '\b') {
            if (expl_ren_len > 0) {
                expl_ren_buf[--expl_ren_len] = 0;
            }
        } else if (is_brick_printable((u8)c) && expl_ren_len < 42) {
            expl_ren_buf[expl_ren_len++] = c;
            expl_ren_buf[expl_ren_len] = 0;
        }
        return;
    }

    if (c == '\b') {
        if (expl_drive == 0 && explorer_go_up()) return;
        w->app_state = 0;
        expl_sel_idx = -1;
        return;
    }

    struct IsoVolume* vol = (expl_drive > 0) ? cur_vol() : 0;
    int total_files = (expl_drive == 0) ? root_cnt
                       : ((vol && vol->loaded) ? vol->file_count : (use_cd_fallback(vol) ? num_cd_files : 0));
    if (c == KEY_UP) {
        if (expl_sel_idx > 0) expl_sel_idx--;
        return;
    }
    if (c == KEY_DOWN) {
        if (expl_sel_idx < total_files - 1) expl_sel_idx++;
        return;
    }

    /* Helper: get selected filename on current drive */
    char sel_name[48] = "";
    u8* sel_c_ent = 0;
    if (expl_sel_idx >= 0) {
        if (expl_drive == 0) {
            fat_get_entry_name_in(expl_dir_clust, expl_sel_idx, sel_name, 48, &sel_c_ent);
        } else if (vol && vol->loaded) {
            if (expl_sel_idx < vol->file_count)
                my_strcpy(sel_name, vol->files[expl_sel_idx].name);
        } else {
            if (expl_sel_idx < num_cd_files)
                my_strcpy(sel_name, cd_files[expl_sel_idx].name);
        }
    }

    /* Ctrl+C (3): Copy */
    if (c == 3 && expl_sel_idx >= 0) {
        if (expl_drive > 0) {
            copy_cd_file(expl_sel_idx);
        } else if (sel_name[0] && sel_c_ent && !(sel_c_ent[11] & 0x10)) {
            clipboard_copy_file(sel_name, 0);
        }
        return;
    }

    /* Ctrl+X (24): Cut / Move */
    if (c == 24 && sel_name[0]) {
        if (expl_drive == 0 && sel_c_ent && !(sel_c_ent[11] & 0x10))
            clipboard_copy_file(sel_name, 1);
        else if (expl_drive > 0)
            clipboard_copy_file(sel_name, 0);
        return;
    }

    /* Ctrl+V (22): Paste */
    if (c == 22 && expl_drive == 0) {
        clipboard_paste_file();
        return;
    }

    /* Delete (127): Delete */
    if ((c == 127 || c == 0x7F) && sel_name[0] && expl_drive == 0) {
        if (recycle_move_to_bin(expl_dir_clust, sel_name) != 0) {
            fat_delete_in(expl_dir_clust, sel_name);
        }
        expl_sel_idx = -1;
        return;
    }

    /* Enter: Open */
    if (c == '\n') {
        if (expl_drive == 0 && sel_c_ent && sel_name[0]) {
            explorer_open_c_entry(sel_c_ent, sel_name);
            return;
        } else if (expl_drive > 0 && expl_sel_idx >= 0) {
            open_cd_file(expl_sel_idx);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Hover link                                                           */
/* ------------------------------------------------------------------ */

int explorer_is_hover_link(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py0 = win_client_y(w), cw = win_client_w(w);

    if (w->app_state == 0) {
        /* Any drive tile in the list */
        return drive_entry_at(px, py0, cw, mx, my) >= 0;
    } else {
        if (mx >= px && mx < px + 32 && my >= py0 && my < py0 + 16) return 1;
        int hy = py0 + 18;
        if (my >= hy + 16 && my < hy + 16 + 16 * 16 && mx >= px && mx < px + cw) return 1;
    }
    return 0;
}
