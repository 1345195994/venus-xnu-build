#ifndef V174_TEST_SHIM_H
#define V174_TEST_SHIM_H
#include <stdbool.h>
#include <stdint.h>

/* Field-level test fixture; real XNU headers are checked separately. */
typedef struct {
    unsigned long v_baseAddr, v_width, v_height, v_rowBytes, v_depth;
} PE_Video;
bool PE_parse_boot_argn(const char *, void *, int);
int PE_current_console(PE_Video *);
int v174_test_printf(const char *, ...) __attribute__((format(printf, 1, 2)));
#define printf v174_test_printf
void venus_bootstrap_init(void);
#endif
