#include "string.h"

int my_strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int my_strlen(const char* s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

void my_memcpy(void* d, const void* s, int n) {
    u8* dd = (u8*)d;
    const u8* ss = (const u8*)s;
    while (n--) *dd++ = *ss++;
}

void my_memset(void* d, u8 v, int n) {
    u8* dd = (u8*)d;
    while (n--) *dd++ = v;
}

void my_strcpy(char* d, const char* s) {
    while ((*d++ = *s++));
}

void my_strcat(char* d, const char* s) {
    while (*d) d++;
    while ((*d++ = *s++));
}

void itoa(char* buf, u32 v) {
    if (!v) { buf[0] = '0'; buf[1] = 0; return; }
    char t[12];
    int i = 0;
    while (v) { t[i++] = '0' + (v % 10); v /= 10; }
    int j = 0;
    for (int k = i - 1; k >= 0; k--) buf[j++] = t[k];
    buf[j] = 0;
}

void itoa_signed(char* buf, int v) {
    if (v == 0) { buf[0] = '0'; buf[1] = 0; return; }
    int j = 0;
    if (v < 0) {
        buf[j++] = '-';
        v = -v;
    }
    char t[12];
    int i = 0;
    u32 uv = (u32)v;
    while (uv) { t[i++] = '0' + (uv % 10); uv /= 10; }
    for (int k = i - 1; k >= 0; k--) buf[j++] = t[k];
    buf[j] = 0;
}

void format_size(char* buf, u32 sz) {
    if (sz >= 1048576) {
        char t[12]; itoa(t, sz / 1048576);
        my_strcpy(buf, t); my_strcat(buf, " MB");
    } else if (sz >= 1024) {
        char t[12]; itoa(t, sz / 1024);
        my_strcpy(buf, t); my_strcat(buf, " KB");
    } else {
        char t[12]; itoa(t, sz);
        my_strcpy(buf, t); my_strcat(buf, " B");
    }
}
