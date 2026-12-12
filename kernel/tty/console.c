/*
 * The Imperial system console (tty0): a full-screen text terminal with the
 * VADOS command header. Output is mirrored to COM1 so the console can also
 * be driven over a serial line (used by the automated tests).
 */
#include "tty.h"
#include "gui.h"
#include "fb.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "pmm.h"
#include "process.h"
#include "sched.h"
#include "serial.h"
#include "theme.h"
#include "timer.h"

#define HEADER_H 92
#define FOOTER_H 22
#define MARGIN   12

static struct tty *con;
static struct canvas *back;
static bool active;
static int term_x, term_y;
static uint64_t last_status_sec = UINT64_MAX;

struct tty *console_tty(void) { return con; }
bool console_is_active(void) { return active; }

static void present_all(void)
{
    fb_present(back, 0, 0, back->w, back->h);
}

static void draw_status(bool present)
{
    const struct theme *th = theme_get();
    int w = back->w;
    char buf[96];
    struct rtc_time rt;
    rtc_read(&rt);
    struct pmm_stats ps;
    pmm_get_stats(&ps);
    uint64_t up = timer_ms() / 1000;

    int x0 = w - 330;
    gfx_fill_rect(back, x0, 14, 320, 64, th->bg2);
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u  %02u:%02u:%02u", rt.year, rt.month, rt.day,
             rt.hour, rt.minute, rt.second);
    gfx_text(back, w - 12 - gfx_text_width(buf, &font_term16b), 16, buf, &font_term16b, th->text);
    snprintf(buf, sizeof(buf), "UPTIME %02lu:%02lu:%02lu", up / 3600, (up / 60) % 60, up % 60);
    gfx_text(back, w - 12 - gfx_text_width(buf, &font_term16), 36, buf, &font_term16, th->text2);
    snprintf(buf, sizeof(buf), "MEM %lu/%lu MiB  TASKS %lu", ps.used_pages * 4 / 1024,
             ps.total_pages * 4 / 1024, process_count());
    gfx_text(back, w - 12 - gfx_text_width(buf, &font_term16), 56, buf, &font_term16, th->text2);
    if (present && active)
        fb_present(back, x0, 14, 320, 64);
}

static void draw_chrome(void)
{
    const struct theme *th = theme_get();
    int w = back->w, h = back->h;
    gfx_fill_rect(back, 0, 0, w, h, th->bg);

    /* header */
    gfx_fill_rect(back, 0, 0, w, HEADER_H, th->bg2);
    gfx_fill_rect(back, 0, 0, w, 3, th->red);
    logo_draw(back, 52, HEADER_H / 2 + 1, 34, th->red, th->steel, th->bg2);
    gfx_text_spaced(back, 104, 14, "VADOS", &font_term32b, th->text, 6);
    gfx_text_spaced(back, 106, 52, "GALACTIC EMPIRE  //  IMPERIAL COMMAND SYSTEM", &font_term16b, th->red, 1);
    gfx_text(back, 106, 70, "Dark Side Edition  -  x86_64 kernel", &font_term16, th->text2);
    gfx_fill_rect(back, 0, HEADER_H, w, 2, th->dark_red);

    /* footer */
    gfx_fill_rect(back, 0, h - FOOTER_H, w, FOOTER_H, th->bg2);
    gfx_fill_rect(back, 0, h - FOOTER_H, w, 1, th->dark_red);
    gfx_text(back, MARGIN, h - FOOTER_H + 3,
             "IMPERIAL TERMINAL  |  'help' lists commands  |  'gui' opens the Imperial Command Center",
             &font_term16, th->steel);
    draw_status(false);
}

void console_redraw(void)
{
    if (!con)
        return;
    draw_chrome();
    const struct theme *th = theme_get();
    term_render(con->term, back, term_x, term_y, &font_term16, th->term_palette, true, true);
    if (active)
        present_all();
}

static void flush(void)
{
    if (!active || !term_is_dirty(con->term))
        return;
    const struct theme *th = theme_get();
    int range = term_render(con->term, back, term_x, term_y, &font_term16, th->term_palette, true, false);
    if (range < 0)
        return;
    int y0 = range >> 16, y1 = range & 0xFFFF;
    fb_present(back, term_x, term_y + y0 * 16, con->term->cols * 8, (y1 - y0) * 16);
}

static void on_output(struct tty *t)
{
    UNUSED(t);
    /* Before multitasking starts render synchronously; afterwards the
     * console thread batches updates. */
    if (!sched_started())
        flush();
}

static void log_sink(enum log_level level, const char *msg)
{
    static const char *const tags[] = {
        "\x1b[90m[ .. ]\x1b[0m ", "\x1b[36m[INFO]\x1b[0m ", "\x1b[31m[ \x1b[97mOK\x1b[31m ]\x1b[0m ",
        "\x1b[33m[WARN]\x1b[0m ", "\x1b[91m[FAIL]\x1b[0m ",
    };
    if (!con)
        return;
    /* write to the terminal grid only: COM1 already received the record */
    const char *tag = tags[level <= LOG_ERROR ? level : 0];
    term_write(con->term, tag, strlen(tag));
    term_write(con->term, msg, strlen(msg));
    term_write(con->term, "\n", 1);
    on_output(con);
}

static void serial_rx(uint8_t b)
{
    tty_input_serial(con, b);
}

static void console_key(const struct key_event *ev)
{
    /* Ctrl+Alt+F7 returns to the desktop when it is running in the background */
    if (ev->pressed && ev->key == KEY_F7 && (ev->mods & MOD_CTRL) && (ev->mods & MOD_ALT)) {
        gui_start();
        return;
    }
    tty_input_key(con, ev);
}

void console_set_active(bool on)
{
    active = on;
    if (on) {
        input_set_key_sink(console_key);
        input_set_mouse_sink(NULL);
        console_redraw();
    }
}

void console_init(void)
{
    if (!fb_ready())
        return;
    struct canvas *screen = fb_screen();
    back = canvas_create(screen->w, screen->h);
    if (!back) {
        klog_err("CONSOLE: cannot allocate back buffer");
        return;
    }
    term_x = MARGIN;
    term_y = HEADER_H + 2 + 8;
    int cols = (screen->w - 2 * MARGIN) / 8;
    int rows = (screen->h - term_y - FOOTER_H - 6) / 16;
    con = tty_create("tty0", cols, rows, true);
    if (!con) {
        klog_err("CONSOLE: cannot allocate tty0");
        return;
    }
    con->on_output = on_output;
    active = true;
    draw_chrome();
    present_all();

    /* replay the boot log so far onto the screen */
    struct log_record r;
    for (uint64_t s = log_first_seq(); log_read(s, &r); s = r.seq + 1)
        if (r.level >= LOG_INFO)
            log_sink((enum log_level)r.level, r.msg);
    log_set_console_sink(log_sink);

    input_set_key_sink(console_key);
    serial_enable_rx(serial_rx);
    klog_ok("CONSOLE: Imperial terminal online (%dx%d characters, tty0 mirrored to COM1)", cols, rows);
}

static int console_thread(void *arg)
{
    UNUSED(arg);
    for (;;) {
        flush();
        uint64_t sec = timer_ms() / 1000;
        if (active && sec != last_status_sec) {
            last_status_sec = sec;
            draw_status(true);
        }
        sched_sleep_ms(16);
    }
    return 0;
}

void console_start_thread(void)
{
    if (con)
        process_create_kernel("console-render", console_thread, NULL, PROC_FLAG_PROTECTED);
}
