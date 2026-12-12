#ifndef VADOS_KSTRING_H
#define VADOS_KSTRING_H

#include "types.h"

void  *memcpy(void *dst, const void *src, size_t n);
void  *memmove(void *dst, const void *src, size_t n);
void  *memset(void *dst, int c, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t max);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
int    strcasecmp(const char *a, const char *b);
char  *strchr(const char *s, int c);
char  *strrchr(const char *s, int c);
char  *strstr(const char *hay, const char *needle);
size_t strlcpy(char *dst, const char *src, size_t size);
size_t strlcat(char *dst, const char *src, size_t size);
char  *strdup(const char *s);

int  isdigit(int c);
int  isspace(int c);
int  isalpha(int c);
int  isalnum(int c);
int  isprint(int c);
int  isxdigit(int c);
int  toupper(int c);
int  tolower(int c);

/* Parse an integer; returns false on malformed input or overflow. */
bool parse_u64(const char *s, uint64_t *out);
bool parse_i64(const char *s, int64_t *out);
/* Parse dotted-quad IPv4 into host-order uint32. */
bool parse_ipv4(const char *s, uint32_t *out);

/* Fill a 64-bit-aligned region quickly (used by graphics code). */
void memset32(uint32_t *dst, uint32_t value, size_t count);

#endif
