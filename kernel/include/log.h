#ifndef VADOS_LOG_H
#define VADOS_LOG_H

#include "types.h"

enum log_level {
    LOG_DEBUG = 0,
    LOG_INFO,
    LOG_OK,
    LOG_WARN,
    LOG_ERROR,
};

#define LOG_MSG_MAX 120
#define LOG_RECORDS 512

struct log_record {
    uint64_t seq;
    uint64_t ms;            /* uptime in milliseconds when logged */
    uint8_t level;
    char msg[LOG_MSG_MAX];
};

void klog(enum log_level level, const char *fmt, ...) PRINTF_FMT(2, 3);
void vklog(enum log_level level, const char *fmt, va_list ap);

#define klog_debug(...) klog(LOG_DEBUG, __VA_ARGS__)
#define klog_info(...)  klog(LOG_INFO, __VA_ARGS__)
#define klog_ok(...)    klog(LOG_OK, __VA_ARGS__)
#define klog_warn(...)  klog(LOG_WARN, __VA_ARGS__)
#define klog_err(...)   klog(LOG_ERROR, __VA_ARGS__)

/* Raw formatted output to the serial port only (debugging aid). */
void serial_printf(const char *fmt, ...) PRINTF_FMT(1, 2);

/* Copies the record with sequence number `seq` (oldest available if older).
 * Returns false once `seq` is beyond the newest record. */
bool log_read(uint64_t seq, struct log_record *out);
uint64_t log_first_seq(void);
uint64_t log_next_seq(void);
uint64_t log_count_level(enum log_level level);
const char *log_level_tag(enum log_level level);

/* Optional sink that mirrors log lines to the boot console. */
typedef void (*log_sink_t)(enum log_level level, const char *msg);
void log_set_console_sink(log_sink_t sink);
void log_set_min_console_level(enum log_level level);

/* ---- Imperial Alerts: user-visible notifications --------------------- */
#define NOTIFY_TITLE_MAX 40
#define NOTIFY_TEXT_MAX  96
#define NOTIFY_MAX       64

struct notification {
    uint64_t id;
    uint64_t ms;
    uint8_t level;          /* enum log_level */
    char title[NOTIFY_TITLE_MAX];
    char text[NOTIFY_TEXT_MAX];
};

void notify_post(enum log_level level, const char *title, const char *fmt, ...) PRINTF_FMT(3, 4);
/* Copy notification with id >= `id` (the oldest such). Returns false when none. */
bool notify_read(uint64_t id, struct notification *out);
uint64_t notify_next_id(void);

#endif
