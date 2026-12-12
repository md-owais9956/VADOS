#ifndef VADOS_TTY_H
#define VADOS_TTY_H

#include "types.h"
#include "input.h"
#include "sync.h"
#include "term.h"

#define TTY_INPUT_SIZE 256

struct tty {
    char name[16];
    struct term *term;
    bool mirror_serial;             /* copy output to COM1 (console only) */
    struct key_event inq[TTY_INPUT_SIZE];
    volatile uint32_t in_head, in_tail;
    struct waitq readers;
    volatile pid_t foreground;      /* user process receiving Ctrl+C */
    void (*on_output)(struct tty *t);
    void *owner;
    uint64_t bytes_out;
    bool hangup;                    /* window closed: readers get EOF */
};

struct tty *tty_create(const char *name, int cols, int rows, bool mirror_serial);
void tty_destroy(struct tty *t);
void tty_write(struct tty *t, const char *s, size_t len);
int  tty_printf(struct tty *t, const char *fmt, ...) PRINTF_FMT(2, 3);
/* Feed a key (may be called from interrupt context). */
void tty_input_key(struct tty *t, const struct key_event *ev);
/* Feed a raw byte from a serial line (handles CR, DEL and ANSI arrows). */
void tty_input_serial(struct tty *t, uint8_t byte);
/* Block until a key press arrives; 0 = ok, -EINTR, -ETIMEDOUT, -EIO on hangup. */
int  tty_getkey(struct tty *t, struct key_event *out, uint64_t timeout_ms);
/* Canonical line input with echo and backspace editing (read() on a tty). */
ssize_t tty_read_line(struct tty *t, char *buf, size_t max);
void tty_hangup(struct tty *t);

/* The system console (tty0) */
void console_init(void);
struct tty *console_tty(void);
void console_set_active(bool active);
bool console_is_active(void);
void console_redraw(void);
void console_start_thread(void);

#endif
