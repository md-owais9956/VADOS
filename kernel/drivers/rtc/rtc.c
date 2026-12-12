/* CMOS real-time clock (MC146818-compatible), read with update-in-progress
 * avoidance and BCD/12-hour decoding. */
#include "timer.h"
#include "cpu.h"

#define CMOS_ADDR 0x70
#define CMOS_DATA 0x71

static uint8_t cmos_read(uint8_t reg)
{
    outb(CMOS_ADDR, reg | 0x80); /* bit 7 keeps NMIs disabled during access */
    return inb(CMOS_DATA);
}

static bool update_in_progress(void)
{
    return cmos_read(0x0A) & 0x80;
}

static void read_raw(uint8_t *v)
{
    while (update_in_progress())
        cpu_pause();
    v[0] = cmos_read(0x00);
    v[1] = cmos_read(0x02);
    v[2] = cmos_read(0x04);
    v[3] = cmos_read(0x07);
    v[4] = cmos_read(0x08);
    v[5] = cmos_read(0x09);
    v[6] = cmos_read(0x32); /* century (if the firmware provides it) */
}

static uint8_t bcd(uint8_t v) { return (uint8_t)((v & 0x0F) + (v >> 4) * 10); }

void rtc_read(struct rtc_time *t)
{
    uint8_t a[7], b[7];
    uint64_t f = irq_save();
    /* read until two consecutive reads agree */
    read_raw(a);
    for (int tries = 0; tries < 5; tries++) {
        read_raw(b);
        bool same = true;
        for (int i = 0; i < 7; i++)
            same &= a[i] == b[i];
        if (same)
            break;
        for (int i = 0; i < 7; i++)
            a[i] = b[i];
    }
    uint8_t status_b = cmos_read(0x0B);
    irq_restore(f);

    bool pm = a[2] & 0x80;
    a[2] &= 0x7F;
    if (!(status_b & 0x04)) { /* BCD mode */
        for (int i = 0; i < 7; i++)
            a[i] = bcd(a[i]);
    }
    if (!(status_b & 0x02) && pm) /* 12-hour mode */
        a[2] = (uint8_t)((a[2] + 12) % 24);

    unsigned century = (a[6] >= 19 && a[6] <= 30) ? a[6] : 20;
    t->second = a[0];
    t->minute = a[1];
    t->hour = a[2];
    t->day = a[3];
    t->month = a[4];
    t->year = (uint16_t)(century * 100 + a[5]);
}

uint64_t rtc_unix_time(void)
{
    static const uint16_t days_before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    struct rtc_time t;
    rtc_read(&t);
    if (t.month < 1 || t.month > 12)
        return 0;
    uint64_t days = 0;
    for (unsigned y = 1970; y < t.year; y++)
        days += (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)) ? 366 : 365;
    days += days_before[t.month - 1];
    if (t.month > 2 && (t.year % 4 == 0 && (t.year % 100 != 0 || t.year % 400 == 0)))
        days++;
    days += t.day - 1u;
    return days * 86400 + t.hour * 3600u + t.minute * 60u + t.second;
}
