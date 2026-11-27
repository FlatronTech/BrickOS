#ifndef STRING_H
#define STRING_H

#include "../core/kernel.h"

#ifdef __cplusplus
extern "C" {
#endif

int  my_strcmp(const char* a, const char* b);
int  my_strlen(const char* s);
void my_memcpy(void* d, const void* s, int n);
void my_memset(void* d, u8 v, int n);
void my_strcpy(char* d, const char* s);
void my_strcat(char* d, const char* s);
void itoa(char* buf, u32 v);
void itoa_signed(char* buf, int v);
void format_size(char* buf, u32 sz);

#ifdef __cplusplus
}
#endif

#endif /* STRING_H */
