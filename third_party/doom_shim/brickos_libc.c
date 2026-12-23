/* brickos_libc.c — Freestanding C runtime shim for doomgeneric on BrickOS */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/time.h>

/* Kernel symbols from BrickOS */
typedef unsigned char u8;
typedef unsigned int  u32;
extern volatile u32 ticks;
extern u32 total_ram_mb;
extern u32 safe_mem_base;
extern u8* doom_wad_data;
extern u32 doom_wad_size;
extern volatile int doom_fullscreen_active;
extern void serial_print(const char* s);
extern void serial_putc(char c);

int errno = 0;

/* ---- Exit recovery via simple i386 setjmp/longjmp ---- */
typedef struct { u32 ebx, esi, edi, ebp, esp, eip; } BrickJmpBuf;
static BrickJmpBuf doom_exit_jmp;
static int doom_jmp_armed = 0;

__attribute__((naked, noinline, returns_twice)) static int brick_setjmp(BrickJmpBuf* b) {
    __asm__ volatile(
        "mov 4(%esp), %eax\n"
        "mov %ebx, 0(%eax)\n"
        "mov %esi, 4(%eax)\n"
        "mov %edi, 8(%eax)\n"
        "mov %ebp, 12(%eax)\n"
        "lea 4(%esp), %ecx\n"
        "mov %ecx, 16(%eax)\n"
        "mov (%esp), %ecx\n"
        "mov %ecx, 20(%eax)\n"
        "xor %eax, %eax\n"
        "ret\n"
    );
}

__attribute__((naked, noinline, noreturn)) static void brick_longjmp(BrickJmpBuf* b, int val) {
    __asm__ volatile(
        "mov 4(%esp), %edx\n"
        "mov 8(%esp), %eax\n"
        "test %eax, %eax\n"
        "jnz 1f\n"
        "inc %eax\n"
        "1:\n"
        "mov 0(%edx), %ebx\n"
        "mov 4(%edx), %esi\n"
        "mov 8(%edx), %edi\n"
        "mov 12(%edx), %ebp\n"
        "mov 16(%edx), %esp\n"
        "jmp *20(%edx)\n"
    );
}

int doom_run_with_exit_guard(void (*fn)(void)) {
    doom_jmp_armed = 1;
    if (brick_setjmp(&doom_exit_jmp) != 0) {
        doom_jmp_armed = 0;
        return 1;
    }
    fn();
    doom_jmp_armed = 0;
    return 0;
}

/* ---- Dynamic Heap Allocator safely above backbuf/Paint/MediaPlayer ---- */
#define BLOCK_MAGIC    0xD00DF00Du

typedef struct HeapBlock {
    u32 magic;
    u32 size; /* payload size */
    int free;
    struct HeapBlock* next;
} HeapBlock;

static HeapBlock* heap_head = NULL;

void doom_heap_reset(void) {
    u32 base = (safe_mem_base >= 0x1000000u) ? (safe_mem_base + 0x1000000u) : 0x2000000u;
    u32 ram_bytes = (total_ram_mb >= 40u) ? (total_ram_mb * 1024u * 1024u) : (64u * 1024u * 1024u);
    u32 hsz = (ram_bytes > base + 0x200000u) ? (ram_bytes - base - 0x100000u) : (12u * 1024u * 1024u);
    if (hsz > 24u * 1024u * 1024u) hsz = 24u * 1024u * 1024u;
    heap_head = (HeapBlock*)base;
    heap_head->magic = BLOCK_MAGIC;
    heap_head->size  = hsz - sizeof(HeapBlock);
    heap_head->free  = 1;
    heap_head->next  = NULL;
}

void* malloc(size_t size) {
    if (!heap_head) doom_heap_reset();
    if (size == 0) size = 16;
    size = (size + 15u) & ~15u;

    HeapBlock* cur = heap_head;
    while (cur) {
        if (cur->free && cur->size >= size) {
            if (cur->size >= size + sizeof(HeapBlock) + 32) {
                HeapBlock* nxt = (HeapBlock*)((u8*)cur + sizeof(HeapBlock) + size);
                nxt->magic = BLOCK_MAGIC;
                nxt->size  = cur->size - size - sizeof(HeapBlock);
                nxt->free  = 1;
                nxt->next  = cur->next;
                cur->size  = (u32)size;
                cur->next  = nxt;
            }
            cur->free = 0;
            return (void*)((u8*)cur + sizeof(HeapBlock));
        }
        cur = cur->next;
    }
    serial_print("[DOOM] malloc OOM!\n");
    return NULL;
}

void* calloc(size_t nmemb, size_t size) {
    size_t total = nmemb * size;
    void* p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void free(void* ptr) {
    if (!ptr) return;
    HeapBlock* blk = (HeapBlock*)((u8*)ptr - sizeof(HeapBlock));
    if (blk->magic != BLOCK_MAGIC) return;
    blk->free = 1;

    /* Coalesce adjacent free blocks */
    HeapBlock* cur = heap_head;
    while (cur && cur->next) {
        if (cur->free && cur->next->free) {
            cur->size += sizeof(HeapBlock) + cur->next->size;
            cur->next = cur->next->next;
        } else {
            cur = cur->next;
        }
    }
}

void* realloc(void* ptr, size_t size) {
    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return NULL; }
    HeapBlock* blk = (HeapBlock*)((u8*)ptr - sizeof(HeapBlock));
    if (blk->size >= size) return ptr;
    void* np = malloc(size);
    if (!np) return NULL;
    memcpy(np, ptr, blk->size);
    free(ptr);
    return np;
}

/* ---- String & Memory Functions ---- */
void* memcpy(void* dest, const void* src, size_t n) {
    u8* d = (u8*)dest;
    const u8* s = (const u8*)src;
    while (n--) *d++ = *s++;
    return dest;
}

void* memmove(void* dest, const void* src, size_t n) {
    u8* d = (u8*)dest;
    const u8* s = (const u8*)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n; s += n;
        while (n--) *--d = *--s;
    }
    return dest;
}

void* memset(void* s, int c, size_t n) {
    u8* p = (u8*)s;
    while (n--) *p++ = (u8)c;
    return s;
}

int memcmp(const void* s1, const void* s2, size_t n) {
    const u8* a = (const u8*)s1;
    const u8* b = (const u8*)s2;
    while (n--) {
        if (*a != *b) return (int)*a - (int)*b;
        a++; b++;
    }
    return 0;
}

size_t strlen(const char* s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

char* strcpy(char* dest, const char* src) {
    char* d = dest;
    while ((*d++ = *src++));
    return dest;
}

char* strncpy(char* dest, const char* src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dest[i] = src[i];
    for (; i < n; i++) dest[i] = '\0';
    return dest;
}

char* strcat(char* dest, const char* src) {
    char* d = dest + strlen(dest);
    while ((*d++ = *src++));
    return dest;
}

char* strncat(char* dest, const char* src, size_t n) {
    char* d = dest + strlen(dest);
    size_t i = 0;
    while (i < n && src[i]) { *d++ = src[i++]; }
    *d = '\0';
    return dest;
}

int strcmp(const char* s1, const char* s2) {
    while (*s1 && (*s1 == *s2)) { s1++; s2++; }
    return (int)(unsigned char)*s1 - (int)(unsigned char)*s2;
}

int strncmp(const char* s1, const char* s2, size_t n) {
    while (n && *s1 && (*s1 == *s2)) { s1++; s2++; n--; }
    if (n == 0) return 0;
    return (int)(unsigned char)*s1 - (int)(unsigned char)*s2;
}

int strcasecmp(const char* s1, const char* s2) {
    while (*s1 && (tolower((unsigned char)*s1) == tolower((unsigned char)*s2))) { s1++; s2++; }
    return tolower((unsigned char)*s1) - tolower((unsigned char)*s2);
}

int strncasecmp(const char* s1, const char* s2, size_t n) {
    while (n && *s1 && (tolower((unsigned char)*s1) == tolower((unsigned char)*s2))) { s1++; s2++; n--; }
    if (n == 0) return 0;
    return tolower((unsigned char)*s1) - tolower((unsigned char)*s2);
}

char* strchr(const char* s, int c) {
    while (*s) {
        if (*s == (char)c) return (char*)s;
        s++;
    }
    return ((char)c == '\0') ? (char*)s : NULL;
}

char* strrchr(const char* s, int c) {
    const char* last = NULL;
    while (*s) {
        if (*s == (char)c) last = s;
        s++;
    }
    if ((char)c == '\0') return (char*)s;
    return (char*)last;
}

char* strstr(const char* haystack, const char* needle) {
    if (!*needle) return (char*)haystack;
    size_t nl = strlen(needle);
    for (; *haystack; haystack++) {
        if (strncmp(haystack, needle, nl) == 0) return (char*)haystack;
    }
    return NULL;
}

char* strdup(const char* s) {
    size_t l = strlen(s) + 1;
    char* p = (char*)malloc(l);
    if (p) memcpy(p, s, l);
    return p;
}

char* strerror(int errnum) {
    (void)errnum;
    return "error";
}

/* ---- Stdlib Misc ---- */
int abs(int j) { return j < 0 ? -j : j; }
long labs(long j) { return j < 0 ? -j : j; }

long strtol(const char* nptr, char** endptr, int base) {
    const char* s = nptr;
    while (isspace((unsigned char)*s)) s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') { s++; }
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2; base = 16;
    } else if (base == 0 && s[0] == '0') {
        s++; base = 8;
    } else if (base == 0) {
        base = 10;
    }
    long res = 0;
    while (*s) {
        int d = -1;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'f') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'F') d = *s - 'A' + 10;
        if (d < 0 || d >= base) break;
        res = res * base + d;
        s++;
    }
    if (endptr) *endptr = (char*)s;
    return neg ? -res : res;
}

unsigned long strtoul(const char* nptr, char** endptr, int base) {
    return (unsigned long)strtol(nptr, endptr, base);
}

int atoi(const char* nptr) { return (int)strtol(nptr, NULL, 10); }
long atol(const char* nptr) { return strtol(nptr, NULL, 10); }
double atof(const char* nptr) {
    const char* s = nptr;
    while (isspace((unsigned char)*s)) s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;
    double res = 0.0;
    while (*s >= '0' && *s <= '9') { res = res * 10.0 + (*s - '0'); s++; }
    if (*s == '.') {
        s++;
        double frac = 0.1;
        while (*s >= '0' && *s <= '9') { res += (*s - '0') * frac; frac *= 0.1; s++; }
    }
    return neg ? -res : res;
}

void exit(int status) {
    (void)status;
    serial_print("[DOOM] exit() called\n");
    doom_fullscreen_active = 0;
    if (doom_jmp_armed) {
        brick_longjmp(&doom_exit_jmp, 1);
    }
    for (;;) __asm__ volatile("hlt");
}

void abort(void) { exit(1); }

char* getenv(const char* name) {
    if (name && strcmp(name, "HOME") == 0) return "/";
    return NULL;
}

int system(const char* cmd) { (void)cmd; return -1; }
int atexit(void (*func)(void)) { (void)func; return 0; }

void qsort(void* base, size_t nmemb, size_t size, int (*compar)(const void*, const void*)) {
    u8* b = (u8*)base;
    u8 tmp[256];
    for (size_t i = 0; i < nmemb; i++) {
        for (size_t j = i + 1; j < nmemb; j++) {
            u8* a = b + i * size;
            u8* c = b + j * size;
            if (compar(a, c) > 0) {
                if (size <= sizeof(tmp)) {
                    memcpy(tmp, a, size);
                    memcpy(a, c, size);
                    memcpy(c, tmp, size);
                } else {
                    for (size_t k = 0; k < size; k++) {
                        u8 t = a[k]; a[k] = c[k]; c[k] = t;
                    }
                }
            }
        }
    }
}

/* ---- Virtual Filesystem (DOOM1.WAD from Multiboot + 16 RAM slots for saves/cfg) ---- */
static FILE std_streams[3];
FILE* stdin  = &std_streams[0];
FILE* stdout = &std_streams[1];
FILE* stderr = &std_streams[2];

#define MAX_OPEN_FILES 16
#define MAX_VFS_FILES  16
#define MAX_VFS_SIZE   (128 * 1024)

typedef struct {
    int used;
    char name[64];
    u8* data;
    size_t size;
    size_t cap;
} VfsFile;

static FILE open_files[MAX_OPEN_FILES];
static VfsFile vfs_files[MAX_VFS_FILES];

static const char* base_name(const char* path) {
    const char* p = strrchr(path, '/');
    if (p) path = p + 1;
    p = strrchr(path, '\\');
    if (p) path = p + 1;
    return path;
}

static int is_wad_name(const char* path) {
    const char* bn = base_name(path);
    return (strcasecmp(bn, "doom1.wad") == 0 || strcasecmp(bn, "doom.wad") == 0);
}

FILE* fopen(const char* path, const char* mode) {
    if (!path || !mode) return NULL;
    int write_mode = (strchr(mode, 'w') != NULL || strchr(mode, 'a') != NULL || strchr(mode, '+') != NULL);

    int slot = -1;
    for (int i = 0; i < MAX_OPEN_FILES; i++) {
        if (!open_files[i].used) { slot = i; break; }
    }
    if (slot < 0) return NULL;
    FILE* f = &open_files[slot];
    memset(f, 0, sizeof(FILE));
    f->vfs_idx = -1;

    /* Check IWAD */
    if (!write_mode && is_wad_name(path) && doom_wad_data && doom_wad_size > 0) {
        f->used  = 1;
        f->rdata = doom_wad_data;
        f->size  = doom_wad_size;
        f->pos   = 0;
        return f;
    }

    /* Check in-memory VFS */
    const char* bn = base_name(path);
    int vidx = -1;
    for (int i = 0; i < MAX_VFS_FILES; i++) {
        if (vfs_files[i].used && strcasecmp(vfs_files[i].name, bn) == 0) {
            vidx = i;
            break;
        }
    }

    if (vidx < 0) {
        if (!write_mode) { errno = ENOENT; return NULL; }
        for (int i = 0; i < MAX_VFS_FILES; i++) {
            if (!vfs_files[i].used) { vidx = i; break; }
        }
        if (vidx < 0) { errno = ENOMEM; return NULL; }
        vfs_files[vidx].used = 1;
        strncpy(vfs_files[vidx].name, bn, 63);
        vfs_files[vidx].cap  = 8192;
        vfs_files[vidx].data = (u8*)malloc(vfs_files[vidx].cap);
        vfs_files[vidx].size = 0;
    } else if (strchr(mode, 'w')) {
        vfs_files[vidx].size = 0;
    }

    f->used    = 1;
    f->wdata   = vfs_files[vidx].data;
    f->rdata   = vfs_files[vidx].data;
    f->size    = vfs_files[vidx].size;
    f->cap     = vfs_files[vidx].cap;
    f->pos     = strchr(mode, 'a') ? f->size : 0;
    f->vfs_idx = vidx;
    return f;
}

int fclose(FILE* f) {
    if (!f || f == stdin || f == stdout || f == stderr) return 0;
    if (f->vfs_idx >= 0) {
        vfs_files[f->vfs_idx].data = f->wdata;
        vfs_files[f->vfs_idx].size = f->size;
        vfs_files[f->vfs_idx].cap  = f->cap;
    }
    f->used = 0;
    return 0;
}

size_t fread(void* ptr, size_t size, size_t nmemb, FILE* f) {
    if (!f || !f->rdata || size == 0 || nmemb == 0) return 0;
    size_t want = size * nmemb;
    size_t avail = (f->pos < f->size) ? (f->size - f->pos) : 0;
    if (want > avail) { want = avail; f->eof = 1; }
    if (want > 0) {
        memcpy(ptr, f->rdata + f->pos, want);
        f->pos += want;
    }
    return want / size;
}

size_t fwrite(const void* ptr, size_t size, size_t nmemb, FILE* f) {
    if (!f) return 0;
    if (f == stdout || f == stderr) {
        const char* s = (const char*)ptr;
        size_t total = size * nmemb;
        for (size_t i = 0; i < total; i++) serial_putc(s[i]);
        return nmemb;
    }
    if (f->vfs_idx < 0 || size == 0 || nmemb == 0) return 0;
    size_t want = size * nmemb;
    if (f->pos + want > MAX_VFS_SIZE) want = (f->pos < MAX_VFS_SIZE) ? (MAX_VFS_SIZE - f->pos) : 0;
    if (f->pos + want > f->cap) {
        size_t ncap = f->cap * 2;
        while (ncap < f->pos + want) ncap *= 2;
        u8* nd = (u8*)realloc(f->wdata, ncap);
        if (!nd) return 0;
        f->wdata = nd;
        f->rdata = nd;
        f->cap   = ncap;
    }
    memcpy(f->wdata + f->pos, ptr, want);
    f->pos += want;
    if (f->pos > f->size) f->size = f->pos;
    return want / size;
}

int fseek(FILE* f, long offset, int whence) {
    if (!f || f == stdin || f == stdout || f == stderr) return -1;
    long np = 0;
    if (whence == SEEK_SET) np = offset;
    else if (whence == SEEK_CUR) np = (long)f->pos + offset;
    else if (whence == SEEK_END) np = (long)f->size + offset;
    if (np < 0) return -1;
    f->pos = (size_t)np;
    f->eof = 0;
    return 0;
}

long ftell(FILE* f) { return f ? (long)f->pos : -1L; }
void rewind(FILE* f) { if (f) { f->pos = 0; f->eof = 0; } }
int feof(FILE* f) { return f ? f->eof : 1; }
int ferror(FILE* f) { return f ? f->err : 0; }
int fflush(FILE* f) { (void)f; return 0; }

int fgetc(FILE* f) {
    unsigned char c;
    if (fread(&c, 1, 1, f) != 1) return EOF;
    return (int)c;
}

int fputc(int c, FILE* f) {
    unsigned char ch = (unsigned char)c;
    if (fwrite(&ch, 1, 1, f) != 1) return EOF;
    return c;
}

int fputs(const char* s, FILE* f) {
    return (int)fwrite(s, 1, strlen(s), f);
}

char* fgets(char* s, int size, FILE* f) {
    if (!s || size <= 0 || !f) return NULL;
    int i = 0;
    while (i < size - 1) {
        int c = fgetc(f);
        if (c == EOF) { if (i == 0) return NULL; break; }
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    s[i] = '\0';
    return s;
}

int remove(const char* path) {
    const char* bn = base_name(path);
    for (int i = 0; i < MAX_VFS_FILES; i++) {
        if (vfs_files[i].used && strcasecmp(vfs_files[i].name, bn) == 0) {
            free(vfs_files[i].data);
            vfs_files[i].used = 0;
            return 0;
        }
    }
    return -1;
}

int rename(const char* oldp, const char* newp) {
    const char* ob = base_name(oldp);
    const char* nb = base_name(newp);
    for (int i = 0; i < MAX_VFS_FILES; i++) {
        if (vfs_files[i].used && strcasecmp(vfs_files[i].name, ob) == 0) {
            strncpy(vfs_files[i].name, nb, 63);
            return 0;
        }
    }
    return -1;
}

int putchar(int c) { serial_putc((char)c); return c; }
int puts(const char* s) { serial_print(s); serial_putc('\n'); return 1; }

int access(const char* pathname, int mode) {
    (void)mode;
    if (is_wad_name(pathname) && doom_wad_data) return 0;
    const char* bn = base_name(pathname);
    for (int i = 0; i < MAX_VFS_FILES; i++) {
        if (vfs_files[i].used && strcasecmp(vfs_files[i].name, bn) == 0) return 0;
    }
    return -1;
}

int stat(const char* pathname, struct stat* sb) {
    if (is_wad_name(pathname) && doom_wad_data) {
        if (sb) { sb->st_mode = 0100444; sb->st_size = (long)doom_wad_size; }
        return 0;
    }
    return -1;
}

int mkdir(const char* pathname, unsigned int mode) { (void)pathname; (void)mode; return 0; }
int usleep(unsigned int usec) {
    u32 ms = usec / 1000;
    if (ms > 0) {
        u32 target = ticks + (ms + 9) / 10;
        while ((int)(ticks - target) < 0) __asm__ volatile("hlt");
    }
    return 0;
}
unsigned int sleep(unsigned int seconds) { usleep(seconds * 1000000u); return 0; }
time_t time(time_t* tloc) { time_t t = (time_t)(ticks / 100); if (tloc) *tloc = t; return t; }
int gettimeofday(struct timeval* tv, void* tz) {
    (void)tz;
    if (tv) { tv->tv_sec = (long)(ticks / 100); tv->tv_usec = (long)((ticks % 100) * 10000); }
    return 0;
}

/* ---- Formatted Printf / Snprintf / Sscanf ---- */
static void out_ch(char* buf, size_t cap, size_t* idx, char c) {
    if (buf && *idx + 1 < cap) buf[*idx] = c;
    (*idx)++;
}

int vsnprintf(char* str, size_t size, const char* fmt, va_list ap) {
    size_t idx = 0;
    while (*fmt) {
        if (*fmt != '%') { out_ch(str, size, &idx, *fmt++); continue; }
        fmt++;
        int zero_pad = 0, left_align = 0, width = 0, prec = -1, is_long = 0;
        while (*fmt == '-' || *fmt == '0' || *fmt == '+' || *fmt == ' ' || *fmt == '#') {
            if (*fmt == '-') left_align = 1;
            else if (*fmt == '0') zero_pad = 1;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else { while (*fmt >= '0' && *fmt <= '9') { prec = prec * 10 + (*fmt - '0'); fmt++; } }
        }
        if (*fmt == 'l') { is_long = 1; fmt++; if (*fmt == 'l') fmt++; }
        (void)is_long;
        char spec = *fmt ? *fmt++ : '\0';
        char tmp[32];
        const char* p = tmp;
        int len = 0, neg = 0;

        int is_num = (spec == 'd' || spec == 'i' || spec == 'u' || spec == 'x' || spec == 'X' || spec == 'p');
        if (spec == '%') { tmp[0] = '%'; len = 1; }
        else if (spec == 'c') { tmp[0] = (char)va_arg(ap, int); len = 1; }
        else if (spec == 's') {
            p = va_arg(ap, const char*);
            if (!p) p = "(null)";
            if (prec >= 0) {
                len = 0;
                while (len < prec && p[len]) len++;
            } else {
                len = (int)strlen(p);
            }
        } else if (spec == 'd' || spec == 'i') {
            long v = va_arg(ap, int);
            if (v < 0) { neg = 1; v = -v; }
            u32 uv = (u32)v;
            int pos = 31;
            if (uv == 0 && prec == 0) {
                len = 0;
            } else {
                do { tmp[pos--] = (char)('0' + (uv % 10)); uv /= 10; } while (uv);
                len = 31 - pos;
            }
            while (prec > len && pos >= 0) { tmp[pos--] = '0'; len++; }
            p = &tmp[pos + 1];
        } else if (spec == 'u' || spec == 'x' || spec == 'X' || spec == 'p') {
            u32 uv = va_arg(ap, u32);
            u32 base = (spec == 'u') ? 10 : 16;
            const char* hex = (spec == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            int pos = 31;
            if (uv == 0 && prec == 0) {
                len = 0;
            } else {
                do { tmp[pos--] = hex[uv % base]; uv /= base; } while (uv);
                len = 31 - pos;
            }
            while (prec > len && pos >= 0) { tmp[pos--] = '0'; len++; }
            p = &tmp[pos + 1];
        } else {
            tmp[0] = spec; len = 1;
        }
        if (is_num && prec >= 0) zero_pad = 0;

        int pad = width - len - (neg ? 1 : 0);
        if (pad < 0) pad = 0;
        if (!left_align && !zero_pad) while (pad--) out_ch(str, size, &idx, ' ');
        if (neg) out_ch(str, size, &idx, '-');
        if (!left_align && zero_pad)  while (pad--) out_ch(str, size, &idx, '0');
        for (int i = 0; i < len; i++) out_ch(str, size, &idx, p[i]);
        if (left_align) while (pad--) out_ch(str, size, &idx, ' ');
    }
    if (str && size > 0) {
        str[(idx < size) ? idx : (size - 1)] = '\0';
    }
    return (int)idx;
}

int vsprintf(char* str, const char* fmt, va_list ap) { return vsnprintf(str, 65536, fmt, ap); }

int snprintf(char* str, size_t size, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(str, size, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char* str, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(str, 65536, fmt, ap);
    va_end(ap);
    return r;
}

int vfprintf(FILE* f, const char* fmt, va_list ap) {
    char buf[512];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n > 0) fwrite(buf, 1, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1), f);
    return n;
}

int vprintf(const char* fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }

int fprintf(FILE* f, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}

int printf(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}

/* ---- 64-bit integer division helpers for i386 freestanding ---- */
unsigned long long __udivdi3(unsigned long long n, unsigned long long d) {
    if (d == 0) return 0;
    unsigned long long q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1ULL);
        if (r >= d) {
            r -= d;
            q |= (1ULL << i);
        }
    }
    return q;
}

unsigned long long __umoddi3(unsigned long long n, unsigned long long d) {
    if (d == 0) return 0;
    unsigned long long r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1ULL);
        if (r >= d) r -= d;
    }
    return r;
}

long long __divdi3(long long a, long long b) {
    int neg = 0;
    unsigned long long ua, ub;
    if (a < 0) { neg = !neg; ua = (unsigned long long)(-a); } else ua = (unsigned long long)a;
    if (b < 0) { neg = !neg; ub = (unsigned long long)(-b); } else ub = (unsigned long long)b;
    unsigned long long q = __udivdi3(ua, ub);
    return neg ? -(long long)q : (long long)q;
}

long long __moddi3(long long a, long long b) {
    int neg = (a < 0);
    unsigned long long ua = (a < 0) ? (unsigned long long)(-a) : (unsigned long long)a;
    unsigned long long ub = (b < 0) ? (unsigned long long)(-b) : (unsigned long long)b;
    unsigned long long r = __umoddi3(ua, ub);
    return neg ? -(long long)r : (long long)r;
}

int sscanf(const char* str, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int matched = 0;
    const char* s = str;
    while (*fmt && *s) {
        if (isspace((unsigned char)*fmt)) {
            while (isspace((unsigned char)*fmt)) fmt++;
            while (isspace((unsigned char)*s)) s++;
            continue;
        }
        if (*fmt != '%') {
            if (*fmt != *s) break;
            fmt++; s++; continue;
        }
        fmt++;
        if (*fmt == 'd' || *fmt == 'i' || *fmt == 'x' || *fmt == 'X') {
            int base = (*fmt == 'x' || *fmt == 'X') ? 16 : ((*fmt == 'i') ? 0 : 10);
            fmt++;
            char* end = NULL;
            long v = strtol(s, &end, base);
            if (end == s) break;
            int* out = va_arg(ap, int*);
            *out = (int)v;
            s = end;
            matched++;
        } else if (*fmt == 's') {
            fmt++;
            while (isspace((unsigned char)*s)) s++;
            if (!*s) break;
            char* out = va_arg(ap, char*);
            while (*s && !isspace((unsigned char)*s)) *out++ = *s++;
            *out = '\0';
            matched++;
        } else {
            break;
        }
    }
    va_end(ap);
    return matched;
}
