/*
 * libvados - the VADOS user-space C library.
 *
 * Thin system call wrappers plus the small subset of the C library that the
 * bundled programs need. Return values follow the kernel convention: negative
 * values are -errno.
 */
#ifndef LIBVADOS_H
#define LIBVADOS_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdbool.h>
#include "vados_abi.h"

typedef int64_t ssize_t;
typedef int32_t pid_t;

/* system calls */
__attribute__((noreturn)) void exit(int code);
ssize_t write(int fd, const void *buf, size_t len);
ssize_t read(int fd, void *buf, size_t len);
int open(const char *path, int flags);
int close(int fd);
pid_t getpid(void);
pid_t getppid(void);
int sleep_ms(uint64_t ms);
int yield(void);
void *sbrk(int64_t increment);
uint64_t uptime_ms(void);
int readdir(int fd, uint64_t index, struct vados_dirent *ent);
int mkdir(const char *path);
int unlink(const char *path);
int stat(const char *path, struct vados_stat *st);
pid_t spawn(const char *path, char *const argv[]);
pid_t waitpid(pid_t pid, int *status);
int meminfo(struct vados_meminfo *mi);
int uname(struct vados_utsname *u);
int kill(pid_t pid);
int getcwd(char *buf, size_t len);
int chdir(const char *path);
int64_t lseek(int fd, int64_t off, int whence);
int procinfo(uint64_t index, struct vados_procinfo *pi);
int gettime(struct vados_time *t);

/* raw access for tests */
int64_t syscall6(uint64_t n, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f);

/* strings */
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t max);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *d, const char *s);
char *strchr(const char *s, int c);
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
int isdigit(int c);
int atoi(const char *s);

/* stdio */
#define STDIN  0
#define STDOUT 1
#define STDERR 2
int printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int snprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int puts(const char *s);
int putchar(int c);
const char *strerror(int err);

/* memory */
void *malloc(size_t size);
void free(void *p);

#endif
