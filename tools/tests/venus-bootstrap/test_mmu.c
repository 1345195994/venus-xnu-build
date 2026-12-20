#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "mmu.h"
#include "mmu_tables.h"

static uint64_t tables[6 * 2048];
static unsigned cases;

/* Decode architectural descriptor fields independently of the builder flags. */
static uint64_t descriptor(uint64_t va, uint64_t pool_pa)
{
	uint64_t l2 = tables[va >> 25];
	if ((l2 & 3) == 1) {
		assert((l2 & UINT64_C(0x0000fffffe000000)) == (va & ~UINT64_C(0x1ffffff)));
		return l2;
	}
	assert((l2 & 3) == 3);
	uint64_t address = l2 & UINT64_C(0x0000ffffffffc000);
	assert(address >= pool_pa && address < pool_pa + sizeof(tables));
	uint64_t *l3 = tables + (address - pool_pa) / 8;
	uint64_t page = l3[(va >> 14) & 2047];
	assert((page & 3) == 3);
	assert((page & UINT64_C(0x0000ffffffffc000)) == va);
	return page;
}

static void verify(struct mmu_table_spec spec, uint64_t pool_pa, unsigned pages, unsigned expected_l3)
{
	unsigned used = 99;
	memset(tables, 0x5a, sizeof(tables));
	assert(mmu_tables_build(tables, pages, pool_pa, &spec, &used) == MMU_TABLE_OK);
	assert(used == expected_l3);
	/* Check every mapped page, including the low-bank protected reservations. */
	for (uint64_t va = 0; va < (UINT64_C(8) << 30); va += 16384) {
		uint64_t d = descriptor(va, pool_pa);
		int image = va >= spec.image_start && va < spec.image_end;
		int fb = va >= spec.fb_start && va < spec.fb_end;
		unsigned attr = (unsigned)((d >> 2) & 7);
		assert(attr == (image ? 1u : fb ? 2u : 0u));
		assert(((d >> 8) & 3) == (image ? 3u : fb ? 2u : 0u));
		assert((d & (UINT64_C(1) << 10)) != 0);
		assert(((d >> 53) & 1) == (image ? 0u : 1u));
		assert(((d >> 54) & 1) == 1);
	}
	for (unsigned i = 256; i < 2048; i++) {
		assert(tables[i] == 0);
	}
	/* A successful build uses only its declared L2 and L3 pages. */
	for (unsigned i = (1 + used) * 2048; i < 6 * 2048; i++) {
		assert(tables[i] == UINT64_C(0x5a5a5a5a5a5a5a5a));
	}
	cases++;
}

static void reject(struct mmu_table_spec spec, uint64_t pool_pa, unsigned pages, int expected)
{
	unsigned used = 99;
	memset(tables, 0x5a, sizeof(tables));
	assert(mmu_tables_build(tables, pages, pool_pa, &spec, &used) == expected);
	assert(used == 99);
	for (unsigned i = 0; i < 6 * 2048; i++) {
		assert(tables[i] == UINT64_C(0x5a5a5a5a5a5a5a5a));
	}
	cases++;
}

int main(void)
{
	assert(FB_PHYS == FB_BASE && FB_PHYS == UINT64_C(0xe2a00000));
	assert((uint64_t)FB_STRIDE * FB_H == 18432000);
	struct mmu_table_spec live = {
		.image_start = 0x80000000, .image_end = 0x80020000,
		.fb_start = FB_PHYS, .fb_end = FB_PHYS + (uint64_t)FB_STRIDE * FB_H,
	};
	verify(live, live.image_start, 4, 2);
	/* Two image blocks plus a distinct framebuffer block fill the minimum pool. */
	struct mmu_table_spec two = live;
	two.image_start = 0x81ff0000; two.image_end = 0x82020000;
	verify(two, two.image_start, 4, 3);
	reject(two, two.image_start, 3, MMU_TABLE_NO_SPACE);
	/* Disjoint image and framebuffer pages may safely share one L3 table. */
	struct mmu_table_spec same = live;
	same.image_start = 0xe2000000; same.image_end = 0xe2020000;
	verify(same, same.image_start, 4, 1);
	/* Half-open ranges that touch do not conflict. */
	same.image_start = live.fb_start - 65536; same.image_end = live.fb_start;
	verify(same, same.image_start, 4, 1);
	same.image_start = live.fb_end; same.image_end = live.fb_end + 65536;
	verify(same, same.image_start, 4, 1);
	/* Exact first/last page handling when the framebuffer crosses a block. */
	struct mmu_table_spec cross = live;
	cross.fb_start = 0xe3ffc000; cross.fb_end = 0xe4004000;
	verify(cross, cross.image_start, 4, 3);
	reject(cross, cross.image_start, 3, MMU_TABLE_NO_SPACE);
	struct mmu_table_spec end = live;
	end.fb_start = (UINT64_C(8) << 30) - 16384; end.fb_end = UINT64_C(8) << 30;
	verify(end, end.image_start, 3, 2);

	struct mmu_table_spec bad = live;
	bad.image_start = live.fb_start; bad.image_end = live.fb_start + 65536;
	reject(bad, bad.image_start, 4, MMU_TABLE_OVERLAP);
	bad = live; bad.fb_start = live.image_end - 16384;
	reject(bad, live.image_start, 4, MMU_TABLE_OVERLAP);
	bad = live; bad.fb_end = bad.fb_start;
	reject(bad, live.image_start, 4, MMU_TABLE_BAD_RANGE);
	bad = live; bad.fb_start++;
	reject(bad, live.image_start, 4, MMU_TABLE_BAD_RANGE);
	bad = live; bad.image_end--;
	reject(bad, live.image_start, 4, MMU_TABLE_BAD_RANGE);
	bad = live; bad.fb_end = (UINT64_C(8) << 30) + 16384;
	reject(bad, live.image_start, 4, MMU_TABLE_BAD_RANGE);
	bad = live; bad.fb_start = UINT64_MAX - 16383; bad.fb_end = 16384;
	reject(bad, live.image_start, 4, MMU_TABLE_BAD_RANGE);
	reject(live, live.image_start + 1, 4, MMU_TABLE_BAD_POOL);
	reject(live, live.image_start - 16384, 4, MMU_TABLE_BAD_POOL);
	reject(live, live.image_end, 4, MMU_TABLE_BAD_POOL);
	reject(live, live.image_end - 16384, 4, MMU_TABLE_BAD_POOL);
	reject(live, live.image_start, 0, MMU_TABLE_BAD_POOL);
	reject(live, live.image_start, 2048 + 2, MMU_TABLE_BAD_POOL);
	reject(live, live.image_start, 1, MMU_TABLE_NO_SPACE);
	unsigned used = 99;
	assert(mmu_tables_build(NULL, 4, live.image_start, &live, &used) == MMU_TABLE_BAD_RANGE);
	assert(mmu_tables_build(tables, 4, live.image_start, NULL, &used) == MMU_TABLE_BAD_RANGE);
	assert(mmu_tables_build(tables, 4, live.image_start, &live, NULL) == MMU_TABLE_BAD_RANGE);
	printf("shim MMU: %u table scenarios and 3 null-input checks passed\n", cases);
	return 0;
}
