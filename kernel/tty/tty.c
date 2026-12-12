/* Terminal devices: output to a term grid, input through a key ring buffer. */
#include "tty.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "process.h"
#include "serial.h"
#include "log.h"

struct tty *tty_create(const char *name, int cols, int rows, bool mirror_serial)
{
    struct tty *t = kzalloc(sizeof(*t));
    if (!t)
        return NULL;
    t->term = term_create(cols, rows);
    if (!t->term) {
        kfree(t);
        return NULL;
    }
    strlcpy(t->name, name, sizeof(t->name));
    t->mirror_serial = mirror_serial;
    return t;
}

void tty_destroy(struct tty *t)
{
    if (!t)
        return;
    term_destroy(t->term);
    kfree(t);
}

void tty_write(struct tty *t, const char *s, size_t len)
{
    if (!t)
        return;
    term_write(t->term, s, len);
    if (t->mirror_serial)
        serial_write(s, len);
    t->bytes_out += len;
    if (t->on_output)
        t->on_output(t);
}

struct tty_buf {
    char data[256];
    size_t n;
    struct tty *t;
};

static void tty_sink(void *ctx, char c)
{
    struct tty_buf *b = ctx;
    b->data[b->n++] = c;
    if (b->n == sizeof(b->data)) {
        tty_write(b->t, b->data, b->n);
        b->n = 0;
    }
}

int tty_printf(struct tty *t, const char *fmt, ...)
{
    struct tty_buf b = { .n = 0, .t = t };
    va_list ap;
    va_start(ap, fmt);
    int n = fmt_format(tty_sink, &b, fmt, ap);
    va_end(ap);
    if (b.n)
        tty_write(t, b.data, b.n);
    return n;
}

void tty_input_key(struct tty *t, const struct key_event *ev)
{
    if (!t || !ev->pressed)
        return;
    /* Ctrl+C terminates the foreground user program. */
    if ((ev->mods & MOD_CTRL) && (ev->key == 'c' || ev->key == 'C') && t->foreground > 0) {
        pid_t victim = t->foreground;
        if (process_kill(victim) == 0)
            tty_write(t, "^C\n", 3);
        return;
    }
    uint32_t next = (t->in_head + 1) % TTY_INPUT_SIZE;
    if (next == t->in_tail)
        return; /* buffer full: drop */
    t->inq[t->in_head] = *ev;
    t->in_head = next;
    waitq_wake_all(&t->readers);
}

void tty_input_serial(struct tty *t, uint8_t b)
{
    static int esc_state;
    struct key_event ev = { 0, 0, true };

    if (esc_state == 1) {
        esc_state = (b == '[') ? 2 : 0;
        return;
    }
    if (esc_state == 2) {
        esc_state = 0;
        switch (b) {
        case 'A': ev.key = KEY_UP; break;
        case 'B': ev.key = KEY_DOWN; break;
        case 'C': ev.key = KEY_RIGHT; break;
        case 'D': ev.key = KEY_LEFT; break;
        case 'H': ev.key = KEY_HOME; break;
        case 'F': ev.key = KEY_END; break;
        default: return;
        }
        tty_input_key(t, &ev);
        return;
    }
    if (b == 0x1B) {
        esc_state = 1;
        return;
    }
    if (b == '\r' || b == '\n') {
        ev.key = KEY_ENTER;
    } else if (b == 0x7F || b == 0x08) {
        ev.key = KEY_BACKSPACE;
    } else if (b == 0x03) {
        ev.key = 'c';
        ev.mods = MOD_CTRL;
    } else if (b == '\t' || (b >= 0x20 && b < 0x7F)) {
        ev.key = b;
    } else {
        return;
    }
    tty_input_key(t, &ev);
}

int tty_getkey(struct tty *t, struct key_event *out, uint64_t timeout_ms)
{
    uint64_t f = irq_save();
    while (t->in_head == t->in_tail) {
        if (t->hangup) {
            irq_restore(f);
            return -EIO;
        }
        int r = waitq_wait(&t->readers, timeout_ms);
        if (r < 0) {
            irq_restore(f);
            return r;
        }
    }
    *out = t->inq[t->in_tail];
    t->in_tail = (t->in_tail + 1) % TTY_INPUT_SIZE;
    irq_restore(f);
    return 0;
}

ssize_t tty_read_line(struct tty *t, char *buf, size_t max)
{
    size_t n = 0;
    if (max == 0)
        return 0;
    for (;;) {
        struct key_event ev;
        int r = tty_getkey(t, &ev, 0);
        if (r == -EIO)
            return (ssize_t)n;  /* EOF */
        if (r < 0)
            return r;
        if (ev.key == KEY_ENTER) {
            tty_write(t, "\n", 1);
            if (n < max)
                buf[n++] = '\n';
            return (ssize_t)n;
        }
        if (ev.key == KEY_BACKSPACE) {
            if (n > 0) {
                n--;
                tty_write(t, "\b \b", 3);
            }
            continue;
        }
        if ((ev.mods & MOD_CTRL) && (ev.key == 'd' || ev.key == 'D') && n == 0)
            return 0;           /* Ctrl+D on an empty line: EOF */
        if (ev.key < 0x20 || ev.key >= 0x7F)
            continue;
        if (n + 1 < max) {
            char c = (char)ev.key;
            buf[n++] = c;
            tty_write(t, &c, 1);
        }
    }
}

void tty_hangup(struct tty *t)
{
    uint64_t f = irq_save();
    t->hangup = true;
    waitq_wake_all(&t->readers);
    irq_restore(f);
}
