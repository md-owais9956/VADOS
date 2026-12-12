/*
 * Kernel log ("dmesg") and Imperial Alerts notification store.
 *
 * Every record goes to COM1 immediately (so a hung or crashed system still
 * leaves a trail on the serial line), into a fixed ring buffer that the shell
 * and GUI read, and optionally to the boot console.
 */
#include "log.h"
#include "kprintf.h"
#include "kstring.h"
#include "serial.h"
#include "timer.h"
#include "cpu.h"

static struct log_record records[LOG_RECORDS];
static uint64_t next_seq;
static uint64_t level_counts[5];
static log_sink_t console_sink;
static enum log_level console_min = LOG_INFO;

static struct notification notes[NOTIFY_MAX];
static uint64_t next_note_id = 1;

static const char *const tags[] = { "DBG", "INFO", " OK ", "WARN", "FAIL" };

const char *log_level_tag(enum log_level level)
{
    return level <= LOG_ERROR ? tags[level] : "????";
}

void log_set_console_sink(log_sink_t sink) { console_sink = sink; }
void log_set_min_console_level(enum log_level level) { console_min = level; }

void vklog(enum log_level level, const char *fmt, va_list ap)
{
    char msg[LOG_MSG_MAX];
    vsnprintf(msg, sizeof(msg), fmt, ap);
    uint64_t ms = timer_ms();

    uint64_t flags = irq_save();
    struct log_record *r = &records[next_seq % LOG_RECORDS];
    r->seq = next_seq++;
    r->ms = ms;
    r->level = (uint8_t)level;
    strlcpy(r->msg, msg, sizeof(r->msg));
    if (level <= LOG_ERROR)
        level_counts[level]++;

    serial_printf("[%5lu.%03lu] [%s] %s\n", ms / 1000, ms % 1000, log_level_tag(level), msg);
    irq_restore(flags);

    if (console_sink && level >= console_min)
        console_sink(level, msg);
}

void klog(enum log_level level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vklog(level, fmt, ap);
    va_end(ap);
}

bool log_read(uint64_t seq, struct log_record *out)
{
    uint64_t flags = irq_save();
    uint64_t first = next_seq > LOG_RECORDS ? next_seq - LOG_RECORDS : 0;
    if (seq < first)
        seq = first;
    bool ok = seq < next_seq;
    if (ok)
        *out = records[seq % LOG_RECORDS];
    irq_restore(flags);
    return ok;
}

uint64_t log_first_seq(void) { return next_seq > LOG_RECORDS ? next_seq - LOG_RECORDS : 0; }
uint64_t log_next_seq(void) { return next_seq; }
uint64_t log_count_level(enum log_level level) { return level <= LOG_ERROR ? level_counts[level] : 0; }

static void serial_sink(void *ctx, char c)
{
    UNUSED(ctx);
    if (c == '\n')
        serial_putc('\r');
    serial_putc(c);
}

void serial_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fmt_format(serial_sink, NULL, fmt, ap);
    va_end(ap);
}

void notify_post(enum log_level level, const char *title, const char *fmt, ...)
{
    char text[NOTIFY_TEXT_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);

    uint64_t flags = irq_save();
    struct notification *n = &notes[next_note_id % NOTIFY_MAX];
    n->id = next_note_id++;
    n->ms = timer_ms();
    n->level = (uint8_t)level;
    strlcpy(n->title, title, sizeof(n->title));
    strlcpy(n->text, text, sizeof(n->text));
    irq_restore(flags);

    klog(level, "ALERT %s: %s", title, text);
}

bool notify_read(uint64_t id, struct notification *out)
{
    uint64_t flags = irq_save();
    uint64_t first = next_note_id > NOTIFY_MAX ? next_note_id - NOTIFY_MAX : 1;
    if (id < first)
        id = first;
    bool ok = id < next_note_id;
    if (ok)
        *out = notes[id % NOTIFY_MAX];
    irq_restore(flags);
    return ok;
}

uint64_t notify_next_id(void) { return next_note_id; }
