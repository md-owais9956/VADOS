/*
 * PC speaker audio (PIT channel 2 square wave gated through port 0x61).
 *
 * The VADOS sound identity is a set of original motifs composed for this
 * project (no film music is reproduced). Playback runs in its own kernel
 * thread so callers never block, and everything is off unless enabled in
 * System Configuration or with `beep`.
 */
#include "sound.h"
#include "cpu.h"
#include "log.h"
#include "process.h"
#include "sched.h"
#include "sync.h"
#include "timer.h"

#define PIT_FREQ 1193182

static bool enabled;
static volatile int pending = -1;
static struct semaphore sound_sem = SEMAPHORE_INIT(0);

static void speaker_on(uint32_t hz)
{
    uint32_t div = PIT_FREQ / (hz ? hz : 1);
    outb(0x43, 0xB6);                   /* channel 2, lo/hi, square wave */
    outb(0x42, (uint8_t)div);
    outb(0x42, (uint8_t)(div >> 8));
    outb(0x61, inb(0x61) | 0x03);       /* gate + speaker data enable */
}

static void speaker_off(void)
{
    outb(0x61, inb(0x61) & 0xFC);
}

void pcspk_tone(uint32_t hz, uint32_t ms)
{
    if (hz < 20 || hz > 20000) {
        speaker_off();
        sched_sleep_ms(ms);
        return;
    }
    speaker_on(hz);
    sched_sleep_ms(ms);
    speaker_off();
}

struct note { uint16_t hz, ms; };

/* Original motifs: a descending minor figure and low pulses. */
static const struct note startup[] = {
    { 196, 220 }, { 0, 40 }, { 196, 220 }, { 0, 40 }, { 233, 160 }, { 175, 160 },
    { 147, 420 }, { 0, 0 },
};
static const struct note alert[] = { { 880, 90 }, { 0, 50 }, { 660, 140 }, { 0, 0 } };
static const struct note click[] = { { 1400, 12 }, { 0, 0 } };
static const struct note shutdown_tune[] = { { 220, 160 }, { 165, 160 }, { 110, 360 }, { 0, 0 } };

static int sound_thread(void *arg)
{
    UNUSED(arg);
    for (;;) {
        sem_down(&sound_sem, 0);
        int id = pending;
        pending = -1;
        const struct note *song = id == SOUND_STARTUP ? startup : id == SOUND_ALERT ? alert
                                : id == SOUND_CLICK ? click : id == SOUND_SHUTDOWN ? shutdown_tune : NULL;
        for (; song && song->ms; song++)
            pcspk_tone(song->hz, song->ms);
    }
    return 0;
}

void sound_init(void)
{
    speaker_off();
    process_create_kernel("audio-relay", sound_thread, NULL, PROC_FLAG_PROTECTED);
    klog_ok("AUDIO: PC speaker driver ready (sound effects %s)", enabled ? "enabled" : "disabled by default");
}

void sound_play(enum sound_id id)
{
    if (!enabled)
        return;
    pending = (int)id;
    sem_up(&sound_sem);
}

void sound_set_enabled(bool on) { enabled = on; }
bool sound_enabled(void) { return enabled; }
