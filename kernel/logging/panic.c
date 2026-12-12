/*
 * Kernel panic: "VADOS IMPERIAL ALERT".
 *
 * Interrupts are disabled, diagnostics (message, registers, CR2, symbolized
 * backtrace) are written to the serial port and drawn directly onto the
 * framebuffer, then the CPU halts. Nothing here allocates memory or takes
 * locks, so it still works when the heap or scheduler is what broke.
 */
#include "panic.h"
#include "cpu.h"
#include "fb.h"
#include "interrupts.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "theme.h"
#include "process.h"
#include "power.h"
#include "timer.h"

struct ksym {
    uint64_t addr;
    const char *name;
};
extern const struct ksym ksym_table[];
extern const uint64_t ksym_count;

static volatile int panicking;

const char *ksym_lookup(uint64_t addr, uint64_t *offset)
{
    uint64_t lo = 0, hi = ksym_count;
    if (!ksym_count || addr < ksym_table[0].addr)
        return NULL;
    while (hi - lo > 1) {
        uint64_t mid = (lo + hi) / 2;
        if (ksym_table[mid].addr <= addr)
            lo = mid;
        else
            hi = mid;
    }
    if (offset)
        *offset = addr - ksym_table[lo].addr;
    return ksym_table[lo].name;
}

/* --- minimal direct-to-framebuffer text output -------------------------- */
static int pan_x, pan_y;

static void pan_line(const char *s, uint32_t color)
{
    if (!fb_ready())
        return;
    struct canvas *c = fb_screen();
    gfx_fill_rect(c, 0, pan_y, c->w, 16, COLOR_BG);
    gfx_text(c, pan_x, pan_y, s, &font_term16, color);
    pan_y += 17;
}

static void pan_printf(uint32_t color, const char *fmt, ...) PRINTF_FMT(2, 3);
static void pan_printf(uint32_t color, const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    serial_printf("%s\n", buf);
    pan_line(buf, color);
}

static void draw_header(const char *subtitle)
{
    serial_printf("\n========================================================\n");
    serial_printf("VADOS IMPERIAL ALERT -- %s\n", subtitle);
    serial_printf("========================================================\n");
    if (!fb_ready())
        return;
    struct canvas *c = fb_screen();
    canvas_reset_clip(c);
    gfx_fill_rect(c, 0, 0, c->w, c->h, COLOR_BG);
    gfx_fill_rect(c, 0, 0, c->w, 6, COLOR_CRITICAL);
    gfx_fill_rect(c, 0, 6, c->w, 90, 0x1A0508);
    logo_draw(c, 60, 51, 36, COLOR_CRITICAL, COLOR_STEEL, 0x1A0508);
    gfx_text_spaced(c, 116, 20, "VADOS IMPERIAL ALERT", &font_term32b, COLOR_CRITICAL, 2);
    gfx_text_spaced(c, 118, 60, subtitle, &font_term16b, COLOR_TEXT, 1);
    gfx_fill_rect(c, 0, 96, c->w, 2, COLOR_DARK_RED);
    pan_x = 24;
    pan_y = 112;
}

static void backtrace(uint64_t rbp, uint64_t rip)
{
    pan_printf(COLOR_AMBER, "BACKTRACE:");
    uint64_t off;
    const char *name = ksym_lookup(rip, &off);
    pan_printf(COLOR_TEXT2, "  #0 %p  %s+0x%lx", (void *)rip, name ? name : "??", name ? off : 0);
    for (int depth = 1; depth < 14; depth++) {
        if (rbp < 0xFFFF800000000000ULL || (rbp & 7))
            break;
        uint64_t *frame = (uint64_t *)rbp;
        uint64_t ret = frame[1];
        if (ret < 0xFFFFFFFF80000000ULL)
            break;
        name = ksym_lookup(ret, &off);
        pan_printf(COLOR_TEXT2, "  #%d %p  %s+0x%lx", depth, (void *)ret, name ? name : "??", name ? off : 0);
        rbp = frame[0];
    }
}

static void footer(void)
{
    struct process *p = process_current();
    if (p)
        pan_printf(COLOR_TEXT2, "ACTIVE TASK: pid %d \"%s\"", p->pid, p->name);
    pan_printf(COLOR_TEXT2, "UPTIME: %lu ms   KERNEL LOG: see serial console (COM1)", timer_ms());
    pan_y += 8;
    pan_printf(COLOR_RED, "SYSTEM HALTED. THE EMPIRE REQUIRES A RESTART.");
}

void panic(const char *fmt, ...)
{
    cpu_cli();
    if (__atomic_exchange_n(&panicking, 1, __ATOMIC_SEQ_CST)) {
        serial_printf("\nnested panic -- halting\n");
        cpu_halt_forever();
    }
    char msg[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    draw_header("KERNEL PANIC - SYSTEM DIAGNOSTICS INITIATED");
    pan_printf(COLOR_TEXT, "REASON: %s", msg);
    pan_y += 8;
    uint64_t rbp;
    __asm__ volatile("mov %%rbp, %0" : "=r"(rbp));
    backtrace(((uint64_t *)rbp)[0], ((uint64_t *)rbp)[1]);
    pan_y += 8;
    footer();
    power_debug_exit(3);
    cpu_halt_forever();
}

void panic_exception(struct interrupt_frame *f)
{
    cpu_cli();
    if (__atomic_exchange_n(&panicking, 1, __ATOMIC_SEQ_CST)) {
        serial_printf("\nnested exception during panic -- halting\n");
        cpu_halt_forever();
    }
    draw_header("CPU EXCEPTION DETECTED - SYSTEM DIAGNOSTICS INITIATED");
    pan_printf(COLOR_CRITICAL, "EXCEPTION %lu: %s   ERROR CODE 0x%lx", f->vector,
               exception_name(f->vector), f->error_code);
    if (f->vector == 14) {
        uint64_t cr2 = read_cr2();
        pan_printf(COLOR_AMBER, "FAULTING ADDRESS (CR2): %p  [%s, %s, %s%s]", (void *)cr2,
                   (f->error_code & 1) ? "protection violation" : "page not present",
                   (f->error_code & 2) ? "write" : "read",
                   (f->error_code & 4) ? "user" : "kernel",
                   (f->error_code & 16) ? ", instruction fetch" : "");
        if (cr2 < 0x1000)
            pan_printf(COLOR_AMBER, "DIAGNOSIS: NULL pointer dereference");
    }
    uint64_t off;
    const char *sym = ksym_lookup(f->rip, &off);
    pan_printf(COLOR_TEXT, "RIP %016lx  %s+0x%lx", f->rip, sym ? sym : "??", sym ? off : 0);
    pan_printf(COLOR_TEXT, "RAX %016lx  RBX %016lx  RCX %016lx  RDX %016lx", f->rax, f->rbx, f->rcx, f->rdx);
    pan_printf(COLOR_TEXT, "RSI %016lx  RDI %016lx  RBP %016lx  RSP %016lx", f->rsi, f->rdi, f->rbp, f->rsp);
    pan_printf(COLOR_TEXT, "R8  %016lx  R9  %016lx  R10 %016lx  R11 %016lx", f->r8, f->r9, f->r10, f->r11);
    pan_printf(COLOR_TEXT, "R12 %016lx  R13 %016lx  R14 %016lx  R15 %016lx", f->r12, f->r13, f->r14, f->r15);
    pan_printf(COLOR_TEXT, "CS %04lx SS %04lx RFLAGS %016lx CR0 %016lx CR3 %016lx CR4 %016lx",
               f->cs, f->ss, f->rflags, read_cr0(), read_cr3(), read_cr4());
    pan_y += 8;
    backtrace(f->rbp, f->rip);
    pan_y += 8;
    footer();
    power_debug_exit(3);
    cpu_halt_forever();
}
