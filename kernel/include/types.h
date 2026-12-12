#ifndef VADOS_TYPES_H
#define VADOS_TYPES_H

/* Freestanding headers provided by the compiler (no host libc). */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>

typedef int64_t ssize_t;
typedef int64_t off_t;
typedef int32_t pid_t;

#define PAGE_SIZE 4096UL

#define ALIGN_UP(x, a)   (((uint64_t)(x) + ((uint64_t)(a) - 1)) & ~((uint64_t)(a) - 1))
#define ALIGN_DOWN(x, a) ((uint64_t)(x) & ~((uint64_t)(a) - 1))
#define IS_ALIGNED(x, a) (((uint64_t)(x) & ((uint64_t)(a) - 1)) == 0)
#define ARRAY_SIZE(a)    (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b)        ((a) < (b) ? (a) : (b))
#define MAX(a, b)        ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
#define ABS(v)           ((v) < 0 ? -(v) : (v))
#define UNUSED(x)        ((void)(x))

#define PACKED     __attribute__((packed))
#define NORETURN   __attribute__((noreturn))
#define ALIGNED(n) __attribute__((aligned(n)))
#define PRINTF_FMT(f, a) __attribute__((format(printf, f, a)))
#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

#define container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

#define STATIC_ASSERT(c, m) _Static_assert(c, m)

#endif
