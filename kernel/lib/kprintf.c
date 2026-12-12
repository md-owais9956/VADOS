/* Freestanding printf-family formatter shared by logging, the shell and the GUI. */
#include "kprintf.h"
#include "kstring.h"

struct spec {
    bool left, zero, plus, space, alt;
    int width;
    int precision;      /* -1 when absent */
    int length;         /* 0 int, 1 long, 2 long long, -1 short, -2 char, 3 size_t */
};

static int emit_padded(fmt_sink_t sink, void *ctx, const char *body, int len,
                       const char *prefix, const struct spec *sp, bool numeric)
{
    int plen = (int)strlen(prefix);
    int zeros = 0;
    int count = 0;

    if (numeric && sp->precision > len)
        zeros = sp->precision - len;
    int total = plen + zeros + len;
    int pad = sp->width > total ? sp->width - total : 0;

    if (numeric && sp->zero && !sp->left && sp->precision < 0) {
        zeros += pad;
        pad = 0;
    }
    if (!sp->left)
        for (int i = 0; i < pad; i++, count++)
            sink(ctx, ' ');
    for (int i = 0; i < plen; i++, count++)
        sink(ctx, prefix[i]);
    for (int i = 0; i < zeros; i++, count++)
        sink(ctx, '0');
    for (int i = 0; i < len; i++, count++)
        sink(ctx, body[i]);
    if (sp->left)
        for (int i = 0; i < pad; i++, count++)
            sink(ctx, ' ');
    return count;
}

static int utoa_base(uint64_t v, unsigned base, bool upper, char *out)
{
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[24];
    int n = 0;
    do {
        tmp[n++] = digits[v % base];
        v /= base;
    } while (v);
    for (int i = 0; i < n; i++)
        out[i] = tmp[n - 1 - i];
    return n;
}

int fmt_format(fmt_sink_t sink, void *ctx, const char *fmt, va_list ap)
{
    int count = 0;

    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            sink(ctx, *fmt);
            count++;
            continue;
        }
        fmt++;
        struct spec sp = { .precision = -1 };

        for (;; fmt++) {
            if (*fmt == '-') sp.left = true;
            else if (*fmt == '0') sp.zero = true;
            else if (*fmt == '+') sp.plus = true;
            else if (*fmt == ' ') sp.space = true;
            else if (*fmt == '#') sp.alt = true;
            else break;
        }
        if (*fmt == '*') {
            sp.width = va_arg(ap, int);
            if (sp.width < 0) {
                sp.left = true;
                sp.width = -sp.width;
            }
            fmt++;
        } else {
            while (isdigit(*fmt))
                sp.width = sp.width * 10 + (*fmt++ - '0');
        }
        if (*fmt == '.') {
            fmt++;
            sp.precision = 0;
            if (*fmt == '*') {
                sp.precision = va_arg(ap, int);
                fmt++;
            } else {
                while (isdigit(*fmt))
                    sp.precision = sp.precision * 10 + (*fmt++ - '0');
            }
        }
        if (*fmt == 'h') {
            sp.length = -1;
            if (*++fmt == 'h') { sp.length = -2; fmt++; }
        } else if (*fmt == 'l') {
            sp.length = 1;
            if (*++fmt == 'l') { sp.length = 2; fmt++; }
        } else if (*fmt == 'z') {
            sp.length = 3;
            fmt++;
        }

        char buf[32];
        int len;
        switch (*fmt) {
        case 'd':
        case 'i': {
            int64_t v;
            if (sp.length == 1 || sp.length == 2) v = va_arg(ap, long);
            else if (sp.length == 3) v = (int64_t)va_arg(ap, ssize_t);
            else v = va_arg(ap, int);
            if (sp.length == -1) v = (short)v;
            if (sp.length == -2) v = (signed char)v;
            const char *prefix = v < 0 ? "-" : sp.plus ? "+" : sp.space ? " " : "";
            uint64_t mag = v < 0 ? (uint64_t)(-(v + 1)) + 1 : (uint64_t)v;
            len = utoa_base(mag, 10, false, buf);
            if (sp.precision == 0 && v == 0) len = 0;
            count += emit_padded(sink, ctx, buf, len, prefix, &sp, true);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'o': {
            uint64_t v;
            if (sp.length == 1 || sp.length == 2) v = va_arg(ap, unsigned long);
            else if (sp.length == 3) v = va_arg(ap, size_t);
            else v = va_arg(ap, unsigned int);
            if (sp.length == -1) v = (unsigned short)v;
            if (sp.length == -2) v = (unsigned char)v;
            unsigned base = (*fmt == 'u') ? 10 : (*fmt == 'o') ? 8 : 16;
            len = utoa_base(v, base, *fmt == 'X', buf);
            if (sp.precision == 0 && v == 0) len = 0;
            const char *prefix = "";
            if (sp.alt && v && base == 16) prefix = *fmt == 'X' ? "0X" : "0x";
            if (sp.alt && base == 8) prefix = "0";
            count += emit_padded(sink, ctx, buf, len, prefix, &sp, true);
            break;
        }
        case 'p': {
            uint64_t v = (uint64_t)va_arg(ap, void *);
            len = utoa_base(v, 16, false, buf);
            sp.precision = 16;
            count += emit_padded(sink, ctx, buf, len, "0x", &sp, true);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            len = sp.precision >= 0 ? (int)strnlen(s, (size_t)sp.precision) : (int)strlen(s);
            count += emit_padded(sink, ctx, s, len, "", &sp, false);
            break;
        }
        case 'c':
            buf[0] = (char)va_arg(ap, int);
            count += emit_padded(sink, ctx, buf, 1, "", &sp, false);
            break;
        case '%':
            sink(ctx, '%');
            count++;
            break;
        case 0:
            return count;
        default:
            sink(ctx, '%');
            sink(ctx, *fmt);
            count += 2;
            break;
        }
    }
    return count;
}

struct buf_ctx {
    char *buf;
    size_t size;
    size_t pos;
};

static void buf_sink(void *ctx, char c)
{
    struct buf_ctx *b = ctx;
    if (b->pos + 1 < b->size)
        b->buf[b->pos] = c;
    b->pos++;
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    struct buf_ctx b = { buf, size, 0 };
    int n = fmt_format(buf_sink, &b, fmt, ap);
    if (size)
        buf[b.pos < size ? b.pos : size - 1] = 0;
    return n;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

void format_size(char *buf, size_t size, uint64_t bytes)
{
    static const char *units[] = { "B", "KiB", "MiB", "GiB", "TiB" };
    unsigned u = 0;
    uint64_t whole = bytes, frac = 0;
    while (whole >= 1024 && u < 4) {
        frac = whole % 1024;
        whole /= 1024;
        u++;
    }
    if (u == 0)
        snprintf(buf, size, "%lu %s", whole, units[u]);
    else
        snprintf(buf, size, "%lu.%lu %s", whole, frac * 10 / 1024, units[u]);
}
