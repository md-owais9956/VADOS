/* Minimal C library pieces for VADOS user programs. */
#include "vados.h"

/* The kernel's formatter (kernel/lib/kprintf.c) is compiled into libvados as
 * well; it needs only these declarations. */
typedef void (*fmt_sink_t)(void *ctx, char c);
int fmt_format(fmt_sink_t sink, void *ctx, const char *fmt, va_list ap);

size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
size_t strnlen(const char *s, size_t max) { size_t n = 0; while (n < max && s[n]) n++; return n; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
int strncmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i] || !a[i])
            return (unsigned char)a[i] - (unsigned char)b[i];
    return 0;
}
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) ; return r; }
char *strchr(const char *s, int c) { for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return 0; } }
void *memcpy(void *d, const void *s, size_t n) { char *x = d; const char *y = s; while (n--) *x++ = *y++; return d; }
void *memset(void *d, int c, size_t n) { char *x = d; while (n--) *x++ = (char)c; return d; }
int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i])
            return x[i] - y[i];
    return 0;
}
int isdigit(int c) { return c >= '0' && c <= '9'; }
int atoi(const char *s)
{
    int v = 0, neg = 0;
    if (*s == '-') { neg = 1; s++; }
    while (isdigit(*s)) v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

/* ---- stdio: buffered writes to stdout ---------------------------------- */
struct outbuf { char data[256]; size_t n; int count; };

static void flush_out(struct outbuf *b)
{
    if (b->n) {
        write(STDOUT, b->data, b->n);
        b->n = 0;
    }
}

static void out_sink(void *ctx, char c)
{
    struct outbuf *b = ctx;
    b->data[b->n++] = c;
    if (b->n == sizeof(b->data))
        flush_out(b);
}

int printf(const char *fmt, ...)
{
    struct outbuf b = { .n = 0 };
    va_list ap;
    va_start(ap, fmt);
    int n = fmt_format(out_sink, &b, fmt, ap);
    va_end(ap);
    flush_out(&b);
    return n;
}

/* snprintf/vsnprintf come from the shared kernel/lib/kprintf.c */

int puts(const char *s)
{
    write(STDOUT, s, strlen(s));
    write(STDOUT, "\n", 1);
    return 0;
}

int putchar(int c)
{
    char ch = (char)c;
    write(STDOUT, &ch, 1);
    return c;
}

const char *strerror(int err)
{
    if (err < 0)
        err = -err;
    switch (err) {
    case ENOENT: return "no such file or directory";
    case EBADF: return "bad file descriptor";
    case ENOMEM: return "out of memory";
    case EFAULT: return "bad address";
    case EEXIST: return "file exists";
    case ENOTDIR: return "not a directory";
    case EISDIR: return "is a directory";
    case EINVAL: return "invalid argument";
    case ENOSPC: return "no space left";
    case EPERM: return "operation not permitted";
    case ESRCH: return "no such process";
    case ENOSYS: return "not implemented";
    case ENOEXEC: return "exec format error";
    default: return "error";
    }
}

/* ---- malloc: first-fit free list on top of sbrk() ---------------------- */
struct block {
    size_t size;            /* payload bytes */
    struct block *next;     /* next free block */
    size_t magic;
    size_t pad;
};
#define BLOCK_MAGIC 0xB10CB10CULL
static struct block *free_list;

void *malloc(size_t size)
{
    size = (size + 15) & ~(size_t)15;
    struct block **pp = &free_list;
    for (struct block *b = free_list; b; pp = &b->next, b = b->next) {
        if (b->size >= size) {
            *pp = b->next;
            b->magic = BLOCK_MAGIC;
            return b + 1;
        }
    }
    struct block *b = sbrk((int64_t)(sizeof(struct block) + size));
    if (b == (void *)-1)
        return 0;
    b->size = size;
    b->magic = BLOCK_MAGIC;
    return b + 1;
}

void free(void *p)
{
    if (!p)
        return;
    struct block *b = (struct block *)p - 1;
    if (b->magic != BLOCK_MAGIC)
        return; /* ignore invalid frees */
    b->magic = 0;
    b->next = free_list;
    free_list = b;
}
