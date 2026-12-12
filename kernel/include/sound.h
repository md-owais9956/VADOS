#ifndef VADOS_SOUND_H
#define VADOS_SOUND_H

#include "types.h"

enum sound_id {
    SOUND_STARTUP,      /* original VADOS boot signature */
    SOUND_ALERT,        /* warning notification */
    SOUND_CLICK,        /* UI feedback */
    SOUND_SHUTDOWN,
};

/* Blocking tone on the PC speaker (PIT channel 2). */
void pcspk_tone(uint32_t hz, uint32_t ms);
/* Queue a sound for asynchronous playback (ignored when sound is disabled). */
void sound_play(enum sound_id id);
void sound_set_enabled(bool on);
bool sound_enabled(void);
void sound_init(void);

#endif
