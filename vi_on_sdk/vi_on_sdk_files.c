/* vi_on_sdk_files.c — the card, as the baremetal tree's programs reach it.
 *
 * Those programs use the C names (fopen, fread, fprintf, printf) and his headers turn them
 * into his own wrapper over FatFs (osWrapper.h: fopen is __fopen, a FILE * is really his
 * FF_WRAP *, fprintf is a macro that writes with f_printf). His wrapper comes with the rest
 * of his library; this is the same contract on its own:
 *
 *   __fopen ... __filelength   files, on FatFs
 *   loadFromZip                one file out of a zip (the romsets)
 *   printf's switches          his printf is a macro: to the serial port and to a log file,
 *                              each behind a flag. Both are off here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vectrex/vectrexInterface.h>
#include <vectrex/osWrapper.h>
#include <vectrex/puff.h>

/* ── printf (vectrexInterface.h) ── */
int   uartOutput;                 /* 1 = his printf also goes to the serial port */
int   logOutput;                  /* 1 = ...and to printf.log on the card */
FILE *__debugf;
volatile int printSemaphore;
int (*old_fprintf)(FILE *stream, const char *format, ...) = (fprintf);   /* the C library's */

/* ── FILES ── */
static FF_WRAP s_files[MAX_FILE_OPEN];

FILE *__fopen(const char *filename, const char *mode)
{
    BYTE how;
    switch (mode[0]) {
    case 'w': how = FA_WRITE | FA_CREATE_ALWAYS; break;
    case 'a': how = FA_WRITE | FA_OPEN_ALWAYS;   break;
    default:  how = FA_READ;                     break;
    }
    if (strchr(mode, '+')) how |= FA_READ | FA_WRITE;
    for (int i = 0; i < MAX_FILE_OPEN; i++) {
        FF_WRAP *f = &s_files[i];
        if (f->used) continue;
        f->result = f_open(&f->file, filename, how);
        if (f->result != FR_OK) return 0;
        if (mode[0] == 'a') f_lseek(&f->file, f_size(&f->file));
        f->used = 1;
        f->pos  = 0;
        return (FILE *)f;
    }
    return 0;
}

#define WRAP(stream) ((FF_WRAP *)(stream))

int __fclose(FILE *stream)
{
    if (!stream) return -1;
    f_close(&WRAP(stream)->file);
    WRAP(stream)->used = 0;
    return 0;
}

size_t __fread(void *ptr, size_t size, size_t nmemb, FILE *stream)
{
    UINT got = 0;
    if (!stream || size == 0) return 0;
    if (f_read(&WRAP(stream)->file, ptr, (UINT)(size * nmemb), &got) != FR_OK) return 0;
    return got / size;
}

size_t __fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream)
{
    UINT put = 0;
    if (!stream || size == 0) return 0;
    if (f_write(&WRAP(stream)->file, ptr, (UINT)(size * nmemb), &put) != FR_OK) return 0;
    return put / size;
}

int __fseek(FILE *stream, long int offset, int whence)
{
    FIL *f = &WRAP(stream)->file;
    long base = (whence == SEEK_CUR) ? (long)f_tell(f) : (whence == SEEK_END) ? (long)f_size(f) : 0;
    return f_lseek(f, (DWORD)(base + offset)) == FR_OK ? 0 : -1;
}

int   __ftell(FILE *stream)        { return (int)f_tell(&WRAP(stream)->file); }
int   __fflush(FILE *stream)       { return stream && f_sync(&WRAP(stream)->file) == FR_OK ? 0 : -1; }
int   __feof(FILE *stream)         { return f_eof(&WRAP(stream)->file); }
int   __filelength(FILE *stream)   { return (int)f_size(&WRAP(stream)->file); }
char *__fgets(char *str, int n, FILE *stream) { return f_gets(str, n, &WRAP(stream)->file); }
int   __fputs(const char *str, FILE *stream)  { return f_puts(str, &WRAP(stream)->file); }
int   __fputc(char c, FILE *stream)           { return f_putc(c, &WRAP(stream)->file); }

int __fgetc(FILE *stream)
{
    unsigned char c;
    return __fread(&c, 1, 1, stream) == 1 ? c : EOF;
}

/* A whole file into a buffer the caller says is large enough; how many bytes, 0 if none. */
int v_loadRAW(const char *filename, unsigned char *largeEnoughBuffer)
{
    FIL f;
    UINT got = 0;
    if (f_open(&f, filename, FA_READ) != FR_OK) return 0;
    if (f_read(&f, largeEnoughBuffer, (UINT)f_size(&f), &got) != FR_OK) got = 0;
    f_close(&f);
    return (int)got;
}

/* The C library's clock and sleep, which his wrapper renames: the time since start-up. */
extern uint32_t uvm2_now_us(void);
int __gettimeofday(struct timeval *tp, struct timezone *tz)
{
    static uint32_t last, wraps;              /* the SDK's microseconds wrap every 71 minutes */
    const uint32_t now = uvm2_now_us();
    (void)tz;
    if (now < last) wraps++;
    last = now;
    const uint64_t us = ((uint64_t)wraps << 32) | now;
    if (tp) { tp->tv_sec = (time_t)(us / 1000000u); tp->tv_usec = (suseconds_t)(us % 1000000u); }
    return 0;
}

unsigned int __sleep(unsigned int seconds)
{
    const uint32_t t0 = uvm2_now_us();
    while ((uint32_t)(uvm2_now_us() - t0) < seconds * 1000000u) { }
    return 0;
}

int __rename(const char *oldName, const char *newName) { return f_rename(oldName, newName) == FR_OK ? 0 : -1; }
int __remove(const char *name) { return f_unlink(name) == FR_OK ? 0 : -1; }

void outputCurrentDirectory(void) { }            /* his wrapper's debug listing, on the serial port */

/* ── ONE FILE OUT OF A ZIP. Returns 0 when `name` (any case) was found and written to
 * `block`, as his loadFromZip does; the caller knows how big the file is. The whole zip is
 * read first: a romset is tens of kilobytes. ── */
#define ZIP_END_SIG        0x06054b50u    /* end of central directory */
#define ZIP_END_MIN        22u
#define ZIP_END_COUNT      10u            /* entries, 16 bit */
#define ZIP_END_DIR_AT     16u            /* offset of the directory, 32 bit */
#define ZIP_DIR_SIG        0x02014b50u
#define ZIP_DIR_FIXED      46u
#define ZIP_DIR_METHOD     10u
#define ZIP_DIR_PACKED     20u
#define ZIP_DIR_SIZE       24u
#define ZIP_DIR_NAME_LEN   28u
#define ZIP_DIR_EXTRA_LEN  30u
#define ZIP_DIR_NOTE_LEN   32u
#define ZIP_DIR_LOCAL_AT   42u
#define ZIP_LOCAL_FIXED    30u
#define ZIP_LOCAL_NAME_LEN 26u
#define ZIP_LOCAL_EXTRA_LEN 28u
#define ZIP_STORED         0u
#define ZIP_DEFLATED       8u

static uint32_t le16(const unsigned char *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const unsigned char *p) { return le16(p) | le16(p + 2) << 16; }

static int same_name(const unsigned char *a, uint32_t n, const char *b)
{
    if (strlen(b) != n) return 0;
    for (uint32_t i = 0; i < n; i++) {
        int x = a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return 1;
}

int loadFromZip(char *zipFile, char *name, unsigned char *block)
{
    FIL f;
    UINT got = 0;
    int result = -1;
    if (f_open(&f, zipFile, FA_READ) != FR_OK) return -1;
    const uint32_t len = (uint32_t)f_size(&f);
    unsigned char *zip = malloc(len);
    if (zip && f_read(&f, zip, len, &got) == FR_OK && got == len && len >= ZIP_END_MIN) {
        /* the end record is the last thing in the file, before an optional comment */
        uint32_t end = len - ZIP_END_MIN;
        while (end > 0 && le32(zip + end) != ZIP_END_SIG) end--;
        if (le32(zip + end) == ZIP_END_SIG) {
            uint32_t at = le32(zip + end + ZIP_END_DIR_AT);
            for (uint32_t n = le16(zip + end + ZIP_END_COUNT); n > 0 && at + ZIP_DIR_FIXED <= len; n--) {
                const unsigned char *d = zip + at;
                if (le32(d) != ZIP_DIR_SIG) break;
                const uint32_t name_len = le16(d + ZIP_DIR_NAME_LEN);
                if (same_name(d + ZIP_DIR_FIXED, name_len, name)) {
                    const unsigned char *local = zip + le32(d + ZIP_DIR_LOCAL_AT);
                    const unsigned char *data = local + ZIP_LOCAL_FIXED + le16(local + ZIP_LOCAL_NAME_LEN)
                                                + le16(local + ZIP_LOCAL_EXTRA_LEN);
                    unsigned long packed = le32(d + ZIP_DIR_PACKED), size = le32(d + ZIP_DIR_SIZE);
                    const uint32_t method = le16(d + ZIP_DIR_METHOD);
                    if (method == ZIP_STORED) { memcpy(block, data, size); result = 0; }
                    else if (method == ZIP_DEFLATED) result = puff(block, &size, data, &packed) == 0 ? 0 : -1;
                    break;
                }
                at += ZIP_DIR_FIXED + name_len + le16(d + ZIP_DIR_EXTRA_LEN) + le16(d + ZIP_DIR_NOTE_LEN);
            }
        }
    }
    free(zip);
    f_close(&f);
    return result;
}
