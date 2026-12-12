#ifndef VADOS_SERVICES_H
#define VADOS_SERVICES_H

/* Starts kernel services, device stacks and the user-facing shell/GUI once
 * the core (memory, interrupts, scheduler, root filesystem) is up. */
void services_start(void);
void process_init(void);

#endif
