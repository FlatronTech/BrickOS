#include "fat.h"
#include "drv_ide.h"
#include "../core/string.h"

static u16 rd16(int o) { return ramdisk[o] | (ramdisk[o + 1] << 8); }

int fat_sect = 0;
int root_sect = 0;
int data_sect = 0;
int root_cnt = 0;
int total_sectors = 2880;
int is_fat16 = 0;
u8* fatp = 0;

void fat_init(void) {
    if (!ramdisk) return;
    int res = rd16(14);
    int nf = ramdisk[16];
    root_cnt = rd16(17);
    fat_sect = res;
    int spf = rd16(22);
    if (spf == 0) spf = rd16(36);
    root_sect = res + nf * spf;
    data_sect = root_sect + (root_cnt * 32 + 511) / 512;
    fatp = ramdisk + fat_sect * 512;
    total_sectors = rd16(19);
    if (!total_sectors) total_sectors = *(u32*)&ramdisk[32];
    if (!total_sectors) total_sectors = 2880;
    if (ramdisk[54] == 'F' && ramdisk[57] == '1' && ramdisk[58] == '6') is_fat16 = 1;
    else is_fat16 = 0;
}

int fat_get(int e) {
    if (!fatp) return 0xFFF;
    if (is_fat16) return ((u16*)fatp)[e];
    int i = e + e / 2;
    int w = fatp[i] | (fatp[i + 1] << 8);
    return (e & 1) ? (w >> 4) : (w & 0xFFF);
}

void fat_name83(const char* in, char* out) {
    while (*in == ' ') in++;
    for (int i = 0; i < 11; i++) out[i] = ' ';
    int i;
    for (i = 0; in[i] && in[i] != '.' && i < 8; i++) {
        out[i] = (in[i] >= 'a' && in[i] <= 'z') ? (in[i] - 32) : in[i];
    }
    const char* d = in;
    while (*d && *d != '.') d++;
    if (*d == '.') {
        for (i = 0; d[1 + i] && i < 3; i++) {
            out[8 + i] = (d[1 + i] >= 'a' && d[1 + i] <= 'z') ? (d[1 + i] - 32) : d[1 + i];
        }
    }
}

static u8 fat_lfn_checksum(const char* n83) {
    u8 sum = 0;
    for (int i = 0; i < 11; i++) {
        sum = ((sum & 1) ? 0x80 : 0) + (sum >> 1) + (u8)n83[i];
    }
    return sum;
}

static int fat_strcasecmp(const char* a, const char* b) {
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca -= 32;
        if (cb >= 'a' && cb <= 'z') cb -= 32;
        if (ca != cb) return (int)(u8)ca - (int)(u8)cb;
        a++; b++;
    }
    return (int)(u8)*a - (int)(u8)*b;
}

static void fat_format_83(const u8* e, char* out, int max_len) {
    int ni = 0;
    for (int j = 0; j < 8 && e[j] != ' ' && ni < max_len - 1; j++) out[ni++] = (char)e[j];
    if (e[8] != ' ' || e[9] != ' ' || e[10] != ' ') {
        if (ni < max_len - 1) out[ni++] = '.';
        for (int j = 8; j < 11 && e[j] != ' ' && ni < max_len - 1; j++) out[ni++] = (char)e[j];
    }
    out[ni] = 0;
}

static void fat_extract_lfn_part(const u8* e, char* lfn_buf, int max_len) {
    int seq = e[0] & 0x1F;
    if (seq < 1 || seq > 5) return;
    int base = (seq - 1) * 13;
    const int offs[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    for (int k = 0; k < 13; k++) {
        u16 ch = e[offs[k]] | (e[offs[k] + 1] << 8);
        int idx = base + k;
        if (idx >= max_len - 1) continue;
        if (ch == 0x0000 || ch == 0xFFFF) {
            if (ch == 0x0000) lfn_buf[idx] = 0;
        } else {
            lfn_buf[idx] = (ch < 128) ? (char)ch : '?';
        }
    }
}

static int fat_needs_lfn(const char* name) {
    if (!name || !name[0]) return 0;
    int base = 0, ext = 0, dots = 0;
    const char* p = name;
    while (*p) {
        char c = *p++;
        if (c == '.') {
            dots++;
            if (dots > 1 || base == 0) return 1;
            continue;
        }
        if (c == ' ' || (c >= 'a' && c <= 'z')) return 1;
        if (dots == 0) {
            base++;
            if (base > 8) return 1;
        } else {
            ext++;
            if (ext > 3) return 1;
        }
    }
    return 0;
}

static void fat_make_alias83(int dir_clust, const char* name, char* out83);

static u8* fat_find_entry_by_name_in(int dir_clust, const char* name, u8** out_lfn_slots, int* out_lfn_cnt) {
    if (out_lfn_cnt) *out_lfn_cnt = 0;
    if (!ramdisk || !name || !name[0]) return 0;

    char n83[11];
    fat_name83(name, n83);
    int check_83 = !fat_needs_lfn(name);

    char lfn_buf[65];
    for (int i = 0; i < 65; i++) lfn_buf[i] = 0;
    u8 lfn_sum = 0;
    int lfn_valid = 0;
    u8* lfn_ptrs[6];
    int lfn_pcount = 0;

    if (dir_clust <= 0) {
        u8* root = ramdisk + root_sect * 512;
        for (int i = 0; i < root_cnt; i++) {
            u8* e = root + i * 32;
            if (e[0] == 0) break;
            if ((u8)e[0] == 0xE5) { lfn_valid = 0; lfn_pcount = 0; continue; }
            if (e[11] == 0x0F) {
                if (e[0] & 0x40) {
                    for (int k = 0; k < 65; k++) lfn_buf[k] = 0;
                    lfn_sum = e[13];
                    lfn_valid = 1;
                    lfn_pcount = 0;
                }
                if (lfn_valid && e[13] == lfn_sum) {
                    fat_extract_lfn_part(e, lfn_buf, 65);
                    if (lfn_pcount < 6) lfn_ptrs[lfn_pcount++] = e;
                } else {
                    lfn_valid = 0; lfn_pcount = 0;
                }
                continue;
            }
            char sname[16];
            fat_format_83(e, sname, 16);
            int matched = 0;
            if (lfn_valid && lfn_buf[0] && lfn_sum == fat_lfn_checksum((const char*)e)) {
                if (fat_strcasecmp(lfn_buf, name) == 0) matched = 1;
            }
            if (!matched && fat_strcasecmp(sname, name) == 0) matched = 1;
            if (!matched && check_83) {
                int ok = 1;
                for (int j = 0; j < 11; j++) if (e[j] != (u8)n83[j]) { ok = 0; break; }
                if (ok) matched = 1;
            }
            if (matched) {
                if (out_lfn_slots && out_lfn_cnt && lfn_valid && lfn_sum == fat_lfn_checksum((const char*)e)) {
                    for (int k = 0; k < lfn_pcount; k++) out_lfn_slots[k] = lfn_ptrs[k];
                    *out_lfn_cnt = lfn_pcount;
                }
                return e;
            }
            lfn_valid = 0; lfn_pcount = 0;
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
            if ((u8)e[0] == 0xE5) { lfn_valid = 0; lfn_pcount = 0; continue; }
            if (e[11] == 0x0F) {
                if (e[0] & 0x40) {
                    for (int k = 0; k < 65; k++) lfn_buf[k] = 0;
                    lfn_sum = e[13];
                    lfn_valid = 1;
                    lfn_pcount = 0;
                }
                if (lfn_valid && e[13] == lfn_sum) {
                    fat_extract_lfn_part(e, lfn_buf, 65);
                    if (lfn_pcount < 6) lfn_ptrs[lfn_pcount++] = e;
                } else {
                    lfn_valid = 0; lfn_pcount = 0;
                }
                continue;
            }
            char sname[16];
            fat_format_83(e, sname, 16);
            int matched = 0;
            if (lfn_valid && lfn_buf[0] && lfn_sum == fat_lfn_checksum((const char*)e)) {
                if (fat_strcasecmp(lfn_buf, name) == 0) matched = 1;
            }
            if (!matched && fat_strcasecmp(sname, name) == 0) matched = 1;
            if (!matched && check_83) {
                int ok = 1;
                for (int j = 0; j < 11; j++) if (e[j] != (u8)n83[j]) { ok = 0; break; }
                if (ok) matched = 1;
            }
            if (matched) {
                if (out_lfn_slots && out_lfn_cnt && lfn_valid && lfn_sum == fat_lfn_checksum((const char*)e)) {
                    for (int k = 0; k < lfn_pcount; k++) out_lfn_slots[k] = lfn_ptrs[k];
                    *out_lfn_cnt = lfn_pcount;
                }
                return e;
            }
            lfn_valid = 0; lfn_pcount = 0;
        }
        cl = fat_get(cl);
    }
    return 0;
}

static u8* fat_find_entry_in(int dir_clust, const char* n83, u8** out_free_slot) {
    if (out_free_slot) *out_free_slot = 0;
    if (!ramdisk) return 0;

    if (dir_clust <= 0) {
        u8* root = ramdisk + root_sect * 512;
        for (int i = 0; i < root_cnt; i++) {
            u8* e = root + i * 32;
            if (e[0] == 0) {
                if (out_free_slot && !*out_free_slot) *out_free_slot = e;
                break;
            }
            if ((u8)e[0] == 0xE5) {
                if (out_free_slot && !*out_free_slot) *out_free_slot = e;
                continue;
            }
            if (e[11] == 0x0F) continue;
            int ok = 1;
            for (int j = 0; j < 11; j++) if (e[j] != (u8)n83[j]) { ok = 0; break; }
            if (ok) return e;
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
            if (e[0] == 0) {
                if (out_free_slot && !*out_free_slot) *out_free_slot = e;
                return 0;
            }
            if ((u8)e[0] == 0xE5) {
                if (out_free_slot && !*out_free_slot) *out_free_slot = e;
                continue;
            }
            if (e[11] == 0x0F) continue;
            int ok = 1;
            for (int j = 0; j < 11; j++) if (e[j] != (u8)n83[j]) { ok = 0; break; }
            if (ok) return e;
        }
        cl = fat_get(cl);
    }
    return 0;
}

static void fat_make_alias83(int dir_clust, const char* name, char* out83) {
    for (int i = 0; i < 11; i++) out83[i] = ' ';
    const char* last_dot = 0;
    for (const char* p = name; *p; p++) if (*p == '.') last_dot = p;

    char base[8]; int bi = 0;
    for (const char* p = name; *p && p != last_dot && bi < 6; p++) {
        char c = *p;
        if (c == ' ' || c == '.') continue;
        if (c >= 'a' && c <= 'z') c -= 32;
        base[bi++] = c;
    }
    if (bi == 0) { base[0] = 'F'; base[1] = 'I'; base[2] = 'L'; base[3] = 'E'; bi = 4; }

    if (last_dot) {
        int ei = 0;
        for (const char* p = last_dot + 1; *p && ei < 3; p++) {
            char c = *p;
            if (c == ' ') continue;
            if (c >= 'a' && c <= 'z') c -= 32;
            out83[8 + ei++] = c;
        }
    }

    for (int n = 1; n <= 99; n++) {
        for (int i = 0; i < 8; i++) out83[i] = ' ';
        int max_b = (n < 10) ? 6 : 5;
        int len_b = (bi < max_b) ? bi : max_b;
        for (int i = 0; i < len_b; i++) out83[i] = base[i];
        out83[len_b] = '~';
        if (n < 10) out83[len_b + 1] = '0' + n;
        else { out83[len_b + 1] = '0' + (n / 10); out83[len_b + 2] = '0' + (n % 10); }
        if (!fat_find_entry_in(dir_clust, out83, 0)) return;
    }
}

int fat_get_entry_name_in(int dir_clust, int idx, char* out_name, int max_len, u8** out_ent) {
    if (out_ent) *out_ent = 0;
    if (!ramdisk || !out_name || max_len < 2) return 0;
    out_name[0] = 0;

    char lfn_buf[65];
    for (int i = 0; i < 65; i++) lfn_buf[i] = 0;
    u8 lfn_sum = 0;
    int lfn_valid = 0;
    int count = 0;

    if (dir_clust <= 0) {
        u8* root = ramdisk + root_sect * 512;
        for (int i = 0; i < root_cnt; i++) {
            u8* e = root + i * 32;
            if (e[0] == 0) break;
            if ((u8)e[0] == 0xE5) { lfn_valid = 0; continue; }
            if (e[11] == 0x0F) {
                if (e[0] & 0x40) {
                    for (int k = 0; k < 65; k++) lfn_buf[k] = 0;
                    lfn_sum = e[13];
                    lfn_valid = 1;
                }
                if (lfn_valid && e[13] == lfn_sum) fat_extract_lfn_part(e, lfn_buf, 65);
                else lfn_valid = 0;
                continue;
            }
            if ((e[11] & 0x08) || e[0] == '.') { lfn_valid = 0; continue; }
            if (count == idx) {
                if (lfn_valid && lfn_buf[0] && lfn_sum == fat_lfn_checksum((const char*)e)) {
                    int k = 0;
                    while (lfn_buf[k] && k < max_len - 1) { out_name[k] = lfn_buf[k]; k++; }
                    out_name[k] = 0;
                } else {
                    fat_format_83(e, out_name, max_len);
                }
                if (out_ent) *out_ent = e;
                return 1;
            }
            count++;
            lfn_valid = 0;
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
            if ((u8)e[0] == 0xE5) { lfn_valid = 0; continue; }
            if (e[11] == 0x0F) {
                if (e[0] & 0x40) {
                    for (int k = 0; k < 65; k++) lfn_buf[k] = 0;
                    lfn_sum = e[13];
                    lfn_valid = 1;
                }
                if (lfn_valid && e[13] == lfn_sum) fat_extract_lfn_part(e, lfn_buf, 65);
                else lfn_valid = 0;
                continue;
            }
            if ((e[11] & 0x08) || e[0] == '.') { lfn_valid = 0; continue; }
            if (count == idx) {
                if (lfn_valid && lfn_buf[0] && lfn_sum == fat_lfn_checksum((const char*)e)) {
                    int k = 0;
                    while (lfn_buf[k] && k < max_len - 1) { out_name[k] = lfn_buf[k]; k++; }
                    out_name[k] = 0;
                } else {
                    fat_format_83(e, out_name, max_len);
                }
                if (out_ent) *out_ent = e;
                return 1;
            }
            count++;
            lfn_valid = 0;
        }
        cl = fat_get(cl);
    }
    return 0;
}

int fat_exists_in(int dir_clust, const char* name) {
    return fat_find_entry_by_name_in(dir_clust, name, 0, 0) != 0;
}

int fat_find_dir_in(int dir_clust, const char* name) {
    u8* e = fat_find_entry_by_name_in(dir_clust, name, 0, 0);
    if (!e || !(e[11] & 0x10)) return -1;
    return e[26] | (e[27] << 8);
}

int fat_read_file_in(int dir_clust, const char* name, u8* dest, int max_sz) {
    if (!ramdisk) return -1;
    u8* e = fat_find_entry_by_name_in(dir_clust, name, 0, 0);
    if (!e || (e[11] & 0x10)) return -1;

    int end_mark = is_fat16 ? 0xFFF8 : 0xFF8;
    int sz = e[28] | (e[29] << 8) | (e[30] << 16) | (e[31] << 24);
    int cl = e[26] | (e[27] << 8);
    int total = 0;

    while (cl >= 2 && cl < end_mark && total < sz && total < max_sz) {
        int s = data_sect + cl - 2;
        if (s >= total_sectors) break;
        u8* p = ramdisk + s * 512;
        int n = sz - total;
        if (n > 512) n = 512;
        if (total + n > max_sz) n = max_sz - total;
        for (int k = 0; k < n; k++) dest[total + k] = p[k];
        total += n;
        cl = fat_get(cl);
    }
    return total;
}

int fat_read_file(const char* name, u8* dest, int max_sz) {
    int r = fat_read_file_in(0, name, dest, max_sz);
    if (r >= 0) return r;
    int sys_cl = fat_find_dir_in(0, "BRICKOS");
    if (sys_cl > 0) {
        r = fat_read_file_in(sys_cl, name, dest, max_sz);
        if (r >= 0) return r;
        int fnt_cl = fat_find_dir_in(sys_cl, "FONTS");
        if (fnt_cl > 0) {
            r = fat_read_file_in(fnt_cl, name, dest, max_sz);
            if (r >= 0) return r;
        }
        int drv_cl = fat_find_dir_in(sys_cl, "DRIVERS");
        if (drv_cl > 0) {
            r = fat_read_file_in(drv_cl, name, dest, max_sz);
            if (r >= 0) return r;
        }
    }
    return -1;
}

static void fat_set_entry(int e, int val) {
    int spf = rd16(22);
    if (spf == 0) spf = rd16(36);
    int nf = ramdisk[16];
    if (nf < 1) nf = 1;

    for (int f = 0; f < nf; f++) {
        u8* fp = ramdisk + (fat_sect + f * spf) * 512;
        if (is_fat16) {
            ((u16*)fp)[e] = (u16)val;
        } else {
            int i = e + e / 2;
            int w = fp[i] | (fp[i + 1] << 8);
            if (e & 1) w = (w & 0x000F) | (val << 4);
            else w = (w & 0xF000) | (val & 0xFFF);
            fp[i] = w & 0xFF;
            fp[i + 1] = (w >> 8) & 0xFF;
        }
    }
}

static int fat_alloc_cluster(void) {
    int max_cl = is_fat16 ? 65000 : (total_sectors - data_sect + 2);
    for (int i = 2; i < max_cl; i++) {
        if (fat_get(i) == 0) return i;
    }
    return -1;
}

static void fat_free_chain(int start_cl) {
    int end_mark = is_fat16 ? 0xFFF8 : 0xFF8;
    int curr = start_cl;
    while (curr >= 2 && curr < end_mark) {
        int next = fat_get(curr);
        fat_set_entry(curr, 0);
        curr = next;
    }
}

/* Allocate a new cluster for a subdirectory when it has no free 32-byte slots */
static u8* fat_dir_alloc_slot(int dir_clust) {
    if (dir_clust <= 0) return 0;
    int end_mark = is_fat16 ? 0xFFF8 : 0xFF8;
    int eoc_val  = is_fat16 ? 0xFFFF : 0xFFF;
    int cl = dir_clust;
    int last_cl = dir_clust;
    while (cl >= 2 && cl < end_mark) {
        last_cl = cl;
        cl = fat_get(cl);
    }
    int new_cl = fat_alloc_cluster();
    if (new_cl < 0) return 0;
    fat_set_entry(new_cl, eoc_val);
    fat_set_entry(last_cl, new_cl);
    int s = data_sect + new_cl - 2;
    if (s < total_sectors) {
        u8* p = ramdisk + s * 512;
        for (int k = 0; k < 512; k++) p[k] = 0;
        return p;
    }
    return 0;
}

static int fat_alloc_slots(int dir_clust, int needed, u8** out_slots) {
    if (needed <= 0 || needed > 7) return -1;
    int run = 0;
    if (dir_clust <= 0) {
        u8* root = ramdisk + root_sect * 512;
        for (int i = 0; i < root_cnt; i++) {
            u8* e = root + i * 32;
            if (e[0] == 0 || (u8)e[0] == 0xE5) {
                out_slots[run++] = e;
                if (run == needed) return 0;
            } else {
                run = 0;
            }
        }
        return -1;
    }

    int end_mark = is_fat16 ? 0xFFF8 : 0xFF8;
    int cl = dir_clust;
    while (cl >= 2 && cl < end_mark) {
        int s = data_sect + cl - 2;
        if (s >= total_sectors) break;
        u8* dir = ramdisk + s * 512;
        for (int i = 0; i < 16; i++) {
            u8* e = dir + i * 32;
            if (e[0] == 0 || (u8)e[0] == 0xE5) {
                out_slots[run++] = e;
                if (run == needed) return 0;
            } else {
                run = 0;
            }
        }
        cl = fat_get(cl);
    }
    /* Allocate a new cluster for subdirectory and continue */
    u8* new_dir = fat_dir_alloc_slot(dir_clust);
    if (!new_dir) return -1;
    for (int i = 0; i < 16; i++) {
        out_slots[run++] = new_dir + i * 32;
        if (run == needed) return 0;
    }
    return -1;
}

static void fat_write_lfn_entries(u8** slots, int n_lfn, const char* name, u8 sum) {
    int len = 0;
    while (name[len]) len++;
    const int offs[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    for (int idx = 0; idx < n_lfn; idx++) {
        int seq = n_lfn - idx; /* written in reverse order on disk */
        u8* le = slots[idx];
        for (int k = 0; k < 32; k++) le[k] = 0;
        le[0] = (u8)(seq | ((idx == 0) ? 0x40 : 0));
        le[11] = 0x0F;
        le[12] = 0;
        le[13] = sum;
        int base = (seq - 1) * 13;
        for (int k = 0; k < 13; k++) {
            int ci = base + k;
            u16 ch = 0xFFFF;
            if (ci < len) ch = (u8)name[ci];
            else if (ci == len) ch = 0x0000;
            le[offs[k]] = ch & 0xFF;
            le[offs[k] + 1] = (ch >> 8) & 0xFF;
        }
    }
}

int fat_write_file_in(int dir_clust, const char* name, const u8* data, int sz) {
    if (!ramdisk || !name || !name[0]) return -1;
    u8* e = fat_find_entry_by_name_in(dir_clust, name, 0, 0);
    char n83[11];

    if (e) {
        if (e[11] & 0x10) return -1; /* cannot overwrite directory as file */
        for (int j = 0; j < 11; j++) n83[j] = (char)e[j];
        int old_cl = e[26] | (e[27] << 8);
        fat_free_chain(old_cl);
    } else {
        int is_lfn = fat_needs_lfn(name);
        if (is_lfn) {
            fat_make_alias83(dir_clust, name, n83);
        } else {
            fat_name83(name, n83);
        }
        int len = 0; while (name[len]) len++;
        if (len > 64) len = 64;
        int n_lfn = is_lfn ? ((len + 12) / 13) : 0;
        u8* slots[7];
        if (fat_alloc_slots(dir_clust, n_lfn + 1, slots) != 0) return -1;
        if (n_lfn > 0) {
            fat_write_lfn_entries(slots, n_lfn, name, fat_lfn_checksum(n83));
        }
        e = slots[n_lfn];
    }

    int clusters = (sz + 511) / 512;
    if (clusters == 0) clusters = 1;
    int first_cl = -1, prev_cl = -1;
    int eoc_val = is_fat16 ? 0xFFFF : 0xFFF;

    for (int i = 0; i < clusters; i++) {
        int cl = fat_alloc_cluster();
        if (cl < 0) {
            fat_free_chain(first_cl);
            return -1;
        }
        fat_set_entry(cl, eoc_val);
        if (prev_cl >= 0) fat_set_entry(prev_cl, cl);
        else first_cl = cl;
        prev_cl = cl;

        int s = data_sect + cl - 2;
        if (s < total_sectors) {
            u8* p = ramdisk + s * 512;
            int n = sz - i * 512;
            if (n > 512) n = 512;
            if (n < 0) n = 0;
            for (int k = 0; k < n; k++) p[k] = data[i * 512 + k];
            for (int k = n; k < 512; k++) p[k] = 0;
        }
    }

    for (int j = 0; j < 11; j++) e[j] = n83[j];
    e[11] = 0x20;
    for (int j = 12; j < 26; j++) e[j] = 0;
    e[26] = first_cl & 0xFF; e[27] = (first_cl >> 8) & 0xFF;
    e[28] = sz & 0xFF; e[29] = (sz >> 8) & 0xFF; e[30] = (sz >> 16) & 0xFF; e[31] = (sz >> 24) & 0xFF;
    return 0;
}

int fat_write_file(const char* name, const u8* data, int sz) {
    return fat_write_file_in(0, name, data, sz);
}

int fat_mkdir_in(int parent_clust, const char* name) {
    if (!ramdisk || !name || !name[0]) return -1;
    u8* existing = fat_find_entry_by_name_in(parent_clust, name, 0, 0);
    if (existing) {
        return (existing[11] & 0x10) ? (existing[26] | (existing[27] << 8)) : -1;
    }
    char n83[11];
    int is_lfn = fat_needs_lfn(name);
    if (is_lfn) fat_make_alias83(parent_clust, name, n83);
    else fat_name83(name, n83);
    int len = 0; while (name[len]) len++;
    if (len > 64) len = 64;
    int n_lfn = is_lfn ? ((len + 12) / 13) : 0;
    u8* slots[7];
    if (fat_alloc_slots(parent_clust, n_lfn + 1, slots) != 0) return -1;
    if (n_lfn > 0) fat_write_lfn_entries(slots, n_lfn, name, fat_lfn_checksum(n83));
    u8* e = slots[n_lfn];

    int cl = fat_alloc_cluster();
    if (cl < 0) return -1;
    int eoc_val = is_fat16 ? 0xFFFF : 0xFFF;
    fat_set_entry(cl, eoc_val);

    int s = data_sect + cl - 2;
    if (s >= total_sectors) {
        fat_set_entry(cl, 0);
        return -1;
    }
    u8* dir = ramdisk + s * 512;
    for (int k = 0; k < 512; k++) dir[k] = 0;

    /* '.' entry */
    dir[0] = '.';
    for (int j = 1; j < 11; j++) dir[j] = ' ';
    dir[11] = 0x10;
    dir[26] = cl & 0xFF; dir[27] = (cl >> 8) & 0xFF;

    /* '..' entry */
    dir[32] = '.'; dir[33] = '.';
    for (int j = 2; j < 11; j++) dir[32 + j] = ' ';
    dir[32 + 11] = 0x10;
    int pcl = (parent_clust > 0) ? parent_clust : 0;
    dir[32 + 26] = pcl & 0xFF; dir[32 + 27] = (pcl >> 8) & 0xFF;

    for (int j = 0; j < 11; j++) e[j] = n83[j];
    e[11] = 0x10;
    for (int j = 12; j < 26; j++) e[j] = 0;
    e[26] = cl & 0xFF; e[27] = (cl >> 8) & 0xFF;
    e[28] = 0; e[29] = 0; e[30] = 0; e[31] = 0;
    fat_flush_to_hdd();
    return cl;
}

static void fat_delete_dir_contents(int dir_clust, int depth) {
    if (dir_clust < 2 || depth > 8) return;
    int end_mark = is_fat16 ? 0xFFF8 : 0xFF8;
    int cl = dir_clust;
    while (cl >= 2 && cl < end_mark) {
        int s = data_sect + cl - 2;
        if (s >= total_sectors) break;
        u8* dir = ramdisk + s * 512;
        for (int i = 0; i < 16; i++) {
            u8* ent = dir + i * 32;
            if (ent[0] == 0) break;
            if ((u8)ent[0] == 0xE5 || ent[11] == 0x0F || ent[0] == '.') continue;
            int child_cl = ent[26] | (ent[27] << 8);
            if (ent[11] & 0x10) {
                fat_delete_dir_contents(child_cl, depth + 1);
            }
            fat_free_chain(child_cl);
            ent[0] = 0xE5;
        }
        cl = fat_get(cl);
    }
}

int fat_delete_in(int dir_clust, const char* name) {
    if (!ramdisk) return -1;
    u8* lfn_slots[6];
    int lfn_cnt = 0;
    u8* e = fat_find_entry_by_name_in(dir_clust, name, lfn_slots, &lfn_cnt);
    if (!e) return -1;
    int cl = e[26] | (e[27] << 8);
    if (e[11] & 0x10) {
        fat_delete_dir_contents(cl, 0);
    }
    fat_free_chain(cl);
    e[0] = 0xE5;
    for (int k = 0; k < lfn_cnt; k++) lfn_slots[k][0] = 0xE5;
    fat_flush_to_hdd();
    return 0;
}

int fat_rename_in(int dir_clust, const char* old_name, const char* new_name) {
    if (!ramdisk || !old_name || !new_name || !new_name[0]) return -1;
    if (fat_strcasecmp(old_name, new_name) == 0 && fat_needs_lfn(old_name) == fat_needs_lfn(new_name)) return 0;
    if (fat_find_entry_by_name_in(dir_clust, new_name, 0, 0) != 0) return -2; /* already exists */
    u8* lfn_slots[6];
    int lfn_cnt = 0;
    u8* old_e = fat_find_entry_by_name_in(dir_clust, old_name, lfn_slots, &lfn_cnt);
    if (!old_e) return -1;

    u8 saved[32];
    for (int j = 0; j < 32; j++) saved[j] = old_e[j];
    old_e[0] = 0xE5;
    for (int k = 0; k < lfn_cnt; k++) lfn_slots[k][0] = 0xE5;

    char n83[11];
    int is_lfn = fat_needs_lfn(new_name);
    if (is_lfn) fat_make_alias83(dir_clust, new_name, n83);
    else fat_name83(new_name, n83);
    int len = 0; while (new_name[len]) len++;
    if (len > 64) len = 64;
    int n_lfn = is_lfn ? ((len + 12) / 13) : 0;
    u8* slots[7];
    if (fat_alloc_slots(dir_clust, n_lfn + 1, slots) != 0) {
        old_e[0] = saved[0];
        return -1;
    }
    if (n_lfn > 0) fat_write_lfn_entries(slots, n_lfn, new_name, fat_lfn_checksum(n83));
    u8* ne = slots[n_lfn];
    for (int j = 0; j < 11; j++) ne[j] = (u8)n83[j];
    for (int j = 11; j < 32; j++) ne[j] = saved[j];
    fat_flush_to_hdd();
    return 0;
}

/* ----------------------------------------------------------------
 * fat_flush_to_hdd
 *
 * Writes the modified in-RAM ramdisk back to /BOOT/RAMDISK.IMG
 * on the installed HDD (drive 0, FAT32 at LBA 2048).
 * Called after every fat_write_file() so user files persist.
 * ---------------------------------------------------------------- */

static u32 _ff_fat_next(int drv, u32 fat1_lba, u32 c, u8* buf) {
    u32 fo = c * 4;
    if (ide_read_sectors(drv, fat1_lba + fo / 512, 1, buf) != 0) return 0x0FFFFFFF;
    u32 v; my_memcpy(&v, buf + fo % 512, 4);
    return v & 0x0FFFFFFF;
}

static int _ff_find_in_dir(int drv, u32 dir_lba, const char* name11, u32* out_clust, u32* out_sz, u8* buf) {
    if (ide_read_sectors(drv, dir_lba, 1, buf) != 0) return 0;
    for (int i = 0; i < 512; i += 32) {
        if (buf[i] == 0x00) return 0;
        if ((u8)buf[i] == 0xE5) continue;
        if (buf[i + 11] == 0x0F) continue;
        int m = 1;
        for (int j = 0; j < 11; j++) if (buf[i+j] != (u8)name11[j]) { m = 0; break; }
        if (!m) continue;
        u16 chi, clo;
        my_memcpy(&chi, buf + i + 20, 2);
        my_memcpy(&clo, buf + i + 26, 2);
        *out_clust = ((u32)chi << 16) | (u32)clo;
        my_memcpy(out_sz, buf + i + 28, 4);
        return 1;
    }
    return 0;
}

int fat_flush_to_hdd(void) {
    if (!ramdisk) return -1;

    u32 rd_size = (u32)total_sectors * 512;
    if (rd_size == 0) return -1;

    const int hdd_drv   = 0;
    const u32 hdd_start = 2048;

    static u8 _hbuf[512];

    /* Read VBR */
    if (ide_read_sectors(hdd_drv, hdd_start, 1, _hbuf) != 0) {
        serial_print("[FAT] flush: HDD VBR unreadable\n");
        return -2;
    }

    /* Verify FAT32 */
    if (!(_hbuf[82]==(u8)0x46 && _hbuf[83]==(u8)0x41 &&
          _hbuf[84]==(u8)0x54 && _hbuf[85]==(u8)0x33)) {
        serial_print("[FAT] flush: HDD not FAT32, skip\n");
        return -3;
    }

    u16 hres16; my_memcpy(&hres16, _hbuf + 14, 2);
    u32 hfatsz; my_memcpy(&hfatsz, _hbuf + 36, 4);
    u8  hspc   = _hbuf[13];
    u32 hf1    = hdd_start + (u32)hres16;
    u32 hdata  = hf1 + 2 * hfatsz;

    /* Scan root dir (cluster 2) for BOOT */
    u32 boot_clust = 0, dummy = 0;
    {
        int found = 0;
        u32 c = 2;
        while (!found && c >= 2 && c < 0x0FFFFFF8) {
            for (u8 s = 0; s < hspc && !found; s++) {
                u32 lba = hdata + (c - 2) * (u32)hspc + s;
                found = _ff_find_in_dir(hdd_drv, lba, "BOOT       ", &boot_clust, &dummy, _hbuf);
            }
            if (!found) c = _ff_fat_next(hdd_drv, hf1, c, _hbuf);
        }
        if (!found) {
            serial_print("[FAT] flush: /BOOT not found on HDD\n");
            return -4;
        }
    }

    /* Scan /BOOT (boot_clust) for RAMDISK IMG */
    u32 rd_clust = 0, rd_sz_hdd = 0;
    {
        int found = 0;
        u32 c = boot_clust;
        while (!found && c >= 2 && c < 0x0FFFFFF8) {
            for (u8 s = 0; s < hspc && !found; s++) {
                u32 lba = hdata + (c - 2) * (u32)hspc + s;
                found = _ff_find_in_dir(hdd_drv, lba, "RAMDISK IMG", &rd_clust, &rd_sz_hdd, _hbuf);
            }
            if (!found) c = _ff_fat_next(hdd_drv, hf1, c, _hbuf);
        }
        if (!found) {
            serial_print("[FAT] flush: RAMDISK IMG not found on HDD\n");
            return -5;
        }
    }
    (void)rd_sz_hdd;

    serial_print("[FAT] flush: writing ramdisk to HDD...\n");

    /* Overwrite each cluster with RAM ramdisk contents */
    u32 c = rd_clust, off = 0;
    while (c >= 2 && c < 0x0FFFFFF8 && off < rd_size) {
        for (u8 s = 0; s < hspc && off < rd_size; s++) {
            u32 lba = hdata + (c - 2) * (u32)hspc + s;
            u32 n   = rd_size - off;
            if (n > 512) n = 512;
            my_memcpy(_hbuf, ramdisk + off, n);
            my_memset(_hbuf + n, 0, 512 - n);
            if (ide_write_sectors(hdd_drv, lba, 1, _hbuf) != 0) {
                serial_print("[FAT] flush: write fail\n");
                return -6;
            }
            off += 512;
        }
        c = _ff_fat_next(hdd_drv, hf1, c, _hbuf);
    }

    serial_print("[FAT] flush: OK (");
    serial_print_dec(off);
    serial_print(" bytes)\n");
    return 0;
}
