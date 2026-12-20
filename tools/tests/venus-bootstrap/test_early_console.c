#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* The host wrapper strips kernel includes and replaces only DSB barriers.
 * All console control flow, writes and framebuffer addressing are real source. */
struct Boot_Video {
	unsigned long v_baseAddr, v_display, v_rowBytes, v_width, v_height, v_depth;
};
unsigned char iso_font[256 * 16];
static unsigned doprnt_calls;
static void _doprnt(const char *fmt, va_list *args, void (*putc_fn)(char), int radix)
{
	(void)fmt; (void)args; (void)radix;
	doprnt_calls++;
	putc_fn('!');
}
#include "sweet_early_under_test.c"

typedef uint64_t vm_map_address_t;
typedef uint64_t tt_entry_t;
#define VM_MIN_KERNEL_ADDRESS UINT64_C(0xfffffe0000000000)
#define ARM_TT_L2_SIZE (UINT64_C(1) << 25)
#define SWEET_EARLY_FB_VA (VM_MIN_KERNEL_ADDRESS + ARM_TT_L2_SIZE)
#define ARM_TT_L1_SHIFT 36
#define ARM_TT_L2_SHIFT 25
#define ARM_TT_L1_INDEX_MASK (UINT64_C(2047) << ARM_TT_L1_SHIFT)
#define ARM_TT_L2_INDEX_MASK (UINT64_C(2047) << ARM_TT_L2_SHIFT)
#define ARM_TTE_VALID 1
#define ARM_TTE_TYPE_MASK 2
#define ARM_TTE_TYPE_TABLE 2
#define ARM_TTE_TYPE_BLOCK 0
#define ARM_TTE_TABLE_MASK UINT64_C(0x0000ffffffffc000)
#define ARM_TTE_EMPTY 0
#define ARM_TTE_BLOCK_SH(x) ((uint64_t)(x) << 8)
#define SH_OUTER_MEMORY 2
#define ARM_TTE_BLOCK_ATTRINDX(x) ((uint64_t)(x) << 2)
#define CACHE_ATTRINDX_WRITECOMB 2
#define ARM_TTE_BLOCK_AF (UINT64_C(1) << 10)
#define ARM_TTE_BLOCK_PNX (UINT64_C(1) << 53)
#define ARM_TTE_BLOCK_NX (UINT64_C(1) << 54)
static vm_map_address_t gVirtBase;
static tt_entry_t l1[2048], l2[2048], *cpu_tte;
static unsigned map_accesses;
static uintptr_t phystokv(uint64_t address)
{
	assert(address == 0x81000000);
	map_accesses++;
	return (uintptr_t)l2;
}
#include "sweet_early_map_under_test.c"

static uint32_t fb[1080 * 2400];
static struct Boot_Video apollo = {0x9c000000, 1, 4320, 1080, 2400, 32};

static void panic_message(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	sweet_early_panic(fmt, &args);
	va_end(args);
}

static void expect_closed(void)
{
	assert(!sweet_early_enabled());
	volatile uint32_t *prior = early_fb;
	/* The unmapped physical pointer would fault if a guard failed. */
	sweet_early_putc('x');
	sweet_early_mark(1, "closed");
	panic_message("closed");
	sweet_early_relocate(0x1234);
	sweet_early_map_final();
	assert(early_fb == prior && doprnt_calls == 0 && map_accesses == 0);
}

static void expect_open(void)
{
	assert(sweet_early_enabled());
	early_fb = fb;
	sweet_early_mark(1, "Apollo");
	assert(fb[(2400 - 32) * 1080 + 48] != 0);
	assert(fb[0] == 0xff000000);
	panic_message("Apollo");
	assert(doprnt_calls == 1);
	gVirtBase = SWEET_EARLY_FB_VA + ARM_TT_L2_SIZE;
	l1[(SWEET_EARLY_FB_VA & ARM_TT_L1_INDEX_MASK) >> ARM_TT_L1_SHIFT] = 0x81000003;
	cpu_tte = l1;
	sweet_early_map_final();
	assert(map_accesses == 1);
	uint64_t slot = l2[(SWEET_EARLY_FB_VA & ARM_TT_L2_INDEX_MASK) >> ARM_TT_L2_SHIFT];
	assert((slot & UINT64_C(0x0000fffffe000000)) == 0x9c000000);
	/* Relocation retains the original writes when the approved layout is live. */
	sweet_early_relocate((uintptr_t)fb);
	assert(early_fb == fb);
}

static void scenario(unsigned which)
{
	assert(early_disabled == 1 && early_configured == 0);
	if (which == 0) { expect_closed(); return; }
	if (which == 1) { sweet_early_configure(&apollo); expect_open(); return; }
	if (which == 2) {
		struct Boot_Video venus = {0xe2a00000, 1, 5760, 1440, 3200, 32};
		sweet_early_configure(&venus); expect_closed(); return;
	}
	if (which == 3) { sweet_early_configure(NULL); expect_closed(); return; }
	if (which < 34) {
		unsigned variation = which - 4, field = variation / 5;
		unsigned long values[] = {0, 1, UINT64_MAX, 0, 0};
		struct Boot_Video bad = apollo;
		/* memcpy avoids aliasing or pointer arithmetic across structure members. */
		unsigned long fields[6];
		memcpy(fields, &bad, sizeof(fields));
		values[3] = fields[field] - 1; values[4] = fields[field] + 1;
		fields[field] = values[variation % 5];
		/* display=1 is the valid literal, so use 2 for that mutation. */
		if (field == 1 && variation % 5 == 1) fields[field] = 2;
		memcpy(&bad, fields, sizeof(fields));
		sweet_early_configure(&bad); expect_closed(); return;
	}
	struct Boot_Video unknown = apollo; unknown.v_width = UINT64_MAX;
	if (which == 34) {
		sweet_early_configure(&apollo); sweet_early_configure(&apollo);
		expect_open(); return;
	}
	if (which == 35) {
		sweet_early_configure(&apollo); sweet_early_configure(&unknown);
		sweet_early_configure(&apollo); expect_closed(); return;
	}
	if (which == 36) {
		sweet_early_configure(&unknown); sweet_early_configure(&apollo);
		expect_closed(); return;
	}
	if (which == 37) {
		sweet_early_configure(&apollo); sweet_early_disable();
		sweet_early_configure(&apollo); expect_closed(); return;
	}
	if (which == 38) {
		sweet_early_configure(NULL); sweet_early_configure(&apollo); expect_closed(); return;
	}
	assert(which == 39);
	sweet_early_disable(); sweet_early_configure(&apollo); expect_closed();
}

int main(void)
{
	_Static_assert(sizeof(struct Boot_Video) == 48, "arm64 Boot_Video size");
	/* Each child starts with the actual C initializer, avoiding state-reset mocks. */
	for (unsigned i = 0; i < 40; i++) {
		pid_t child = fork();
		assert(child >= 0);
		if (child == 0) { scenario(i); _exit(0); }
		int status;
		assert(waitpid(child, &status, 0) == child);
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
			fprintf(stderr, "early console scenario %u failed\n", i); return 1;
		}
	}
	puts("legacy early console: 40 isolated ASan/UBSan scenarios passed");
	return 0;
}
