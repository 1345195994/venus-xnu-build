#ifndef VENUS_TOUCH_TEST_SHIM_H
#define VENUS_TOUCH_TEST_SHIM_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
typedef uintptr_t vm_offset_t;
typedef size_t vm_size_t;
typedef int kern_return_t;
typedef int wait_result_t;
typedef uintptr_t thread_t;
#define NSEC_PER_MSEC 1000000u
#define THREAD_UNINT 0
#define THREAD_CONTINUE_NULL NULL
#define KERN_SUCCESS 0
uint32_t venus_test_mmio_read(vm_offset_t, uint32_t);
void venus_test_mmio_write(vm_offset_t, uint32_t, uint32_t);
void clock_interval_to_deadline(unsigned, unsigned, uint64_t *);
uint64_t mach_absolute_time(void);
int assert_wait_deadline(void *, int, uint64_t);
void thread_block(void *);
void delay(unsigned);
thread_t current_thread(void);
void thread_deallocate(thread_t);
kern_return_t kernel_thread_start(void (*)(void *, wait_result_t), void *, thread_t *);
int PE_parse_boot_argn(const char *, void *, int);
#endif
