#ifndef VADOS_TIMER_H
#define VADOS_TIMER_H

#include "types.h"

#define TIMER_HZ 1000

void timer_init(void);
uint64_t timer_ticks(void);
uint64_t timer_ms(void);
/* Busy-wait (usable before the scheduler runs / with interrupts on). */
void timer_busy_wait_ms(uint64_t ms);

/* Real-time clock (CMOS) */
struct rtc_time {
    uint16_t year;
    uint8_t month, day, hour, minute, second;
};
void rtc_read(struct rtc_time *t);
uint64_t rtc_unix_time(void);   /* seconds since 1970-01-01 (UTC as kept by the RTC) */

#endif
