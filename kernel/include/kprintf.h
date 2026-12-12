#ifndef VADOS_KPRINTF_H
#define VADOS_KPRINTF_H

#include "types.h"

/* Output sink used by the formatter: called once per produced character. */
typedef void (*fmt_sink_t)(void *ctx, char c);

/* Core formatter. Supports %d %i %u %x %X %o %p %s %c %% with the flags
 * '-', '0', ' ', '+', width, precision (also '*') and the length modifiers
 * hh, h, l, ll, z. Returns the number of characters produced. */
int fmt_format(fmt_sink_t sink, void *ctx, const char *fmt, va_list ap);

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int snprintf(char *buf, size_t size, const char *fmt, ...) PRINTF_FMT(3, 4);

/* Human-readable size, e.g. "512 MiB". */
void format_size(char *buf, size_t size, uint64_t bytes);

#endif
