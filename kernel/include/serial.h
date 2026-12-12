#ifndef VADOS_SERIAL_H
#define VADOS_SERIAL_H

#include "types.h"

/* Returns true only if the UART passed its loopback self-test. */
bool serial_init(void);
bool serial_present(void);
void serial_putc(char c);
void serial_write(const char *s, size_t len);
/* Enable the receive interrupt; received bytes go to the callback. */
void serial_enable_rx(void (*on_byte)(uint8_t byte));

#endif
