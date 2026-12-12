#ifndef VADOS_POWER_H
#define VADOS_POWER_H

#include "types.h"

/* ACPI */
void acpi_init(uint64_t rsdp_phys);
bool acpi_available(void);
uint32_t acpi_cpu_count(void);       /* enabled processors listed in the MADT */
const char *acpi_oem(void);
/* Find an ACPI table by signature (e.g. "FACP"); returns a kernel pointer. */
void *acpi_find_table(const char *sig);

NORETURN void power_reboot(void);
NORETURN void power_shutdown(void);
/* QEMU isa-debug-exit device (port 0xF4): exits the emulator with status
 * (code << 1) | 1. Harmless on hardware without the device. */
void power_debug_exit(uint8_t code);

#endif
