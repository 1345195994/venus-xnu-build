#pragma once
#include <stdint.h>

/* Boot the SWEETXNU payload found in the ABL ramdisk; returns only on error. */
const char *loader_boot(uintptr_t dtb);

/* Report CurrentEL, the EL2 controls and the timer-access result. */
void el_probe(void);

/* Enter the kernel at EL1 even when Qualcomm ABL left the shim at EL2. */
__attribute__((noreturn)) void xnu_enter(uint64_t boot_args_pa, uintptr_t entry_pa);
