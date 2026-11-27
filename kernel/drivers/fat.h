#ifndef FAT_H
#define FAT_H

#include "../core/kernel.h"
#include "drv_ide.h"

#ifdef __cplusplus
extern "C" {
#endif

extern int data_sect;
extern int total_sectors;

void fat_init(void);
int  fat_read_file(const char* name, u8* dest, int max_sz);
int  fat_write_file(const char* name, const u8* data, int sz);
int  fat_read_file_in(int dir_clust, const char* name, u8* dest, int max_sz);
int  fat_write_file_in(int dir_clust, const char* name, const u8* data, int sz);
int  fat_mkdir_in(int parent_clust, const char* name);
int  fat_delete_in(int dir_clust, const char* name);
int  fat_rename_in(int dir_clust, const char* old_name, const char* new_name);
int  fat_find_dir_in(int dir_clust, const char* name);
int  fat_exists_in(int dir_clust, const char* name);
int  fat_flush_to_hdd(void);
void fat_name83(const char* in, char* out);
int  fat_get(int e);
int  fat_get_entry_name_in(int dir_clust, int idx, char* out_name, int max_len, u8** out_ent);

#ifdef __cplusplus
}
#endif

#endif /* FAT_H */
