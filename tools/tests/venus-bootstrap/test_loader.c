#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BOOT_LINE_LENGTH 608
static _Alignas(8) uint8_t payload_bytes[4096], destination[2048];
static uint64_t source_size;
static unsigned copies, zeros;

static void con_hex2(const char *label, const char *a, uint32_t va, const char *b, uint32_t vb)
{
	(void)label; (void)a; (void)va; (void)b; (void)vb;
}

/* Replace physical access only. Reject any out-of-buffer access before memcpy,
 * while retaining the loader's rounded word-copy and whole-word zero semantics. */
static void copy64(uintptr_t dst, uintptr_t src, uint64_t n)
{
	uint64_t rounded = (n + 7) & ~UINT64_C(7);
	assert((dst & 7) == 0 && (src & 7) == 0 && rounded >= n);
	assert(dst >= (uintptr_t)destination && dst <= (uintptr_t)destination + sizeof(destination));
	assert(rounded <= (uintptr_t)destination + sizeof(destination) - dst);
	assert(src >= (uintptr_t)payload_bytes && src <= (uintptr_t)payload_bytes + source_size);
	assert(rounded <= (uintptr_t)payload_bytes + source_size - src);
	copies++;
	memcpy((void *)dst, (const void *)src, rounded);
}

static void zero64(uintptr_t dst, uint64_t n)
{
	assert((dst & 7) == 0 && (n & 7) == 0);
	assert(dst >= (uintptr_t)destination && dst <= (uintptr_t)destination + sizeof(destination));
	assert(n <= (uintptr_t)destination + sizeof(destination) - dst);
	zeros++;
	memset((void *)dst, 0, n);
}

#include "loader_under_test.c"

static struct payload *fixture(void)
{
	memset(payload_bytes, 0, sizeof(payload_bytes));
	memset(destination, 0xa5, sizeof(destination));
	copies = zeros = 0;
	source_size = sizeof(payload_bytes);
	struct payload *p = (struct payload *)payload_bytes;
	p->version = 1; p->nsegs = 2;
	p->virt_base = UINT64_C(0xfffffe0006000000);
	p->phys_base = (uintptr_t)destination; p->mem_size = sizeof(destination);
	p->kernel_end = p->virt_base + 512;
	p->adt_off = 0x900; p->adt_size = 16;
	p->segs[0] = (struct payload_seg){p->virt_base + 128, 32, 0x400, 13};
	p->segs[1] = (struct payload_seg){p->virt_base + 256, 64, 0x420, 16};
	for (unsigned i = 0; i < 13; i++) payload_bytes[0x400 + i] = (uint8_t)(i + 1);
	for (unsigned i = 0; i < 16; i++) payload_bytes[0x420 + i] = (uint8_t)(i + 33);
	return p;
}

static void expect_rejected(struct payload *p, const char *expected)
{
	const char *result = run_payload(p, source_size);
	assert(result && strcmp(result, expected) == 0);
	assert(copies == 0 && zeros == 0);
	for (unsigned i = 0; i < sizeof(destination); i++) assert(destination[i] == 0xa5);
}

int main(void)
{
	_Static_assert(sizeof(struct payload) == 0x2a8, "actual payload header layout");
	unsigned cases = 0;
	struct payload *p = fixture();
	assert(run_payload(p, source_size) == NULL && copies == 2 && zeros == 2);
	assert(memcmp(destination + 128, payload_bytes + 0x400, 13) == 0);
	for (unsigned i = 141; i < 160; i++) assert(destination[i] == 0);
	assert(memcmp(destination + 256, payload_bytes + 0x420, 16) == 0);
	for (unsigned i = 272; i < 320; i++) assert(destination[i] == 0);
	assert(destination[127] == 0xa5 && destination[160] == 0xa5 && destination[320] == 0xa5);
	cases++;
	/* Invalid descriptors at either position must stop all destination writes. */
	for (unsigned slot = 0; slot < 2; slot++) {
		for (unsigned mutation = 0; mutation < 11; mutation++) {
			p = fixture(); struct payload_seg *s = &p->segs[slot];
			switch (mutation) {
			case 0: s->vmaddr = p->virt_base - 8; break;
			case 1: s->vmaddr++; break;
			case 2: s->vmaddr = UINT64_MAX - 7; s->vmsize = 16; break;
			case 3: s->vmaddr = p->virt_base + p->mem_size; break;
			case 4: s->vmsize = 8; s->file_size = 9; break;
			case 5: s->vmsize = 10; s->file_size = 9; break;
			case 6: s->file_off = source_size + 8; break;
			case 7: s->file_off = source_size - 8; s->file_size = 9; break;
			case 8: s->file_off++; break;
			case 9: s->vmsize--; break;
			case 10: s->file_size = UINT64_MAX - 3; break;
			}
			expect_rejected(p, "bad payload segment"); cases++;
		}
	}
	p = fixture(); p->phys_base++; expect_rejected(p, "bad payload segment"); cases++;
	p = fixture(); source_size = sizeof(*p) - 1; expect_rejected(p, "bad payload header"); cases++;
	p = fixture(); source_size = sizeof(*p) + p->nsegs * sizeof(struct payload_seg) - 1;
	expect_rejected(p, "bad payload header"); cases++;
	p = fixture(); p->nsegs = 0; expect_rejected(p, "bad payload header"); cases++;
	p = fixture(); p->nsegs = 65; expect_rejected(p, "bad payload header"); cases++;
	p = fixture(); p->phys_base = UINT64_MAX - 15; expect_rejected(p, "bad payload memory"); cases++;
	p = fixture(); p->virt_base = UINT64_MAX - 15; expect_rejected(p, "bad payload memory"); cases++;
	p = fixture(); p->kernel_end = p->virt_base - 8; expect_rejected(p, "bad payload memory"); cases++;
	p = fixture(); p->segs[1].file_off = source_size - 16;
	assert(run_payload(p, source_size) == NULL); cases++;
	p = fixture(); p->segs[1].vmaddr = p->virt_base + p->mem_size - 64;
	assert(run_payload(p, source_size) == NULL); cases++;
	p = fixture(); p->segs[1].file_size = 0;
	assert(run_payload(p, source_size) == NULL);
	for (unsigned i = 256; i < 320; i++) assert(destination[i] == 0);
	cases++;
	printf("loader segment contract: %u ASan/UBSan scenarios passed\n", cases);
	return 0;
}
