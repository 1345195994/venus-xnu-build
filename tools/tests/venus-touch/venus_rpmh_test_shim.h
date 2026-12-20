#ifndef VENUS_RPMH_TEST_SHIM_H
#define VENUS_RPMH_TEST_SHIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

typedef uintptr_t vm_offset_t;
typedef size_t vm_size_t;
typedef int vm_prot_t;
#define VM_PROT_READ 1
#define VM_PROT_WRITE 2
#define NSEC_PER_MSEC 1000000u

uint32_t venus_rpmh_test_read(vm_offset_t, uint32_t);
void venus_rpmh_test_write(vm_offset_t, uint32_t, uint32_t);
void clock_interval_to_deadline(unsigned, unsigned, uint64_t *);
uint64_t mach_absolute_time(void);
/* Added for the current, compiled GMU owner extension. This touch-only suite
 * supplies aborting stubs for these unexercised GPU entry points. */
uintptr_t venus_rpmh_test_current_thread(void);
void absolutetime_to_nanoseconds(uint64_t, uint64_t *);
vm_offset_t ml_io_map_with_prot(vm_offset_t, vm_size_t, vm_prot_t);
void delay(unsigned);
int PE_parse_boot_argn(const char *, void *, int);
int venus_rpmh_test_log(const char *, ...);

#define bzero(pointer, length) memset((pointer), 0, (length))
#define printf venus_rpmh_test_log
#endif
