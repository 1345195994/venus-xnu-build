#ifndef VENUS_CPUFREQ_TEST_SHIM_H
#define VENUS_CPUFREQ_TEST_SHIM_H
#include <stdbool.h>
#include <stdint.h>
typedef uintptr_t vm_offset_t;
typedef uintptr_t vm_size_t;
typedef void *DTEntry;
#define kSuccess 0
#define printf(...) venus_cpufreq_test_printf(__VA_ARGS__)
int venus_cpufreq_test_printf(const char *, ...);
int SecureDTLookupEntry(DTEntry, const char *, DTEntry *);
bool venus_cpufreq_test_prop(DTEntry, const char *, const void **, unsigned int *);
uint32_t venus_cpufreq_test_arg(const char *);
vm_offset_t venus_cpufreq_test_map(uint64_t, uint32_t);
uint32_t venus_cpufreq_test_read(vm_offset_t, uint32_t);
void venus_cpufreq_test_write(vm_offset_t, uint32_t, uint32_t);
void venus_cpufreq_test_delay_us(uint32_t);
void venus_cpufreq_test_reset_driver_state(void);
#endif
