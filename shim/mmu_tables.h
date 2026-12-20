#pragma once
#include <stdint.h>

/* Pure table construction. All input ranges are [start, end), page-aligned. */
#define MMU_PG_SHIFT 14u
#define MMU_PG_SIZE (1ULL << MMU_PG_SHIFT)
#define MMU_BLK_SHIFT 25u
#define MMU_BLK_SIZE (1ULL << MMU_BLK_SHIFT)
#define MMU_NENT 2048u
#define MMU_MAP_END (8ULL << 30)

#define MMU_D_BLOCK 1ULL
#define MMU_D_TABLE 3ULL
#define MMU_D_PAGE 3ULL
#define MMU_D_ATTR(i) ((uint64_t)(i) << 2)
#define MMU_D_SH_OUTER (2ULL << 8)
#define MMU_D_SH_INNER (3ULL << 8)
#define MMU_D_AF (1ULL << 10)
#define MMU_D_PXN (1ULL << 53)
#define MMU_D_UXN (1ULL << 54)
#define MMU_DEV_FLAGS (MMU_D_ATTR(0) | MMU_D_AF | MMU_D_PXN | MMU_D_UXN)
#define MMU_WB_FLAGS (MMU_D_ATTR(1) | MMU_D_SH_INNER | MMU_D_AF | MMU_D_UXN)
#define MMU_NC_FLAGS (MMU_D_ATTR(2) | MMU_D_SH_OUTER | MMU_D_AF | MMU_D_PXN | MMU_D_UXN)

struct mmu_table_spec {
	uint64_t image_start, image_end;
	uint64_t fb_start, fb_end;
};

enum mmu_table_result {
	MMU_TABLE_OK = 0,
	MMU_TABLE_BAD_RANGE = -1,
	MMU_TABLE_OVERLAP = -2,
	MMU_TABLE_NO_SPACE = -3,
	MMU_TABLE_BAD_POOL = -4,
};

static int
mmu_tables_range_valid(uint64_t start, uint64_t end)
{
	return start < end && end <= MMU_MAP_END &&
	    ((start | end) & (MMU_PG_SIZE - 1)) == 0;
}

static int
mmu_tables_intersects(uint64_t start, uint64_t end, uint64_t lo, uint64_t hi)
{
	return start < hi && lo < end;
}

/* Validate before touching the pool. pool_pa is separate from the host pointer
 * so host tests can inspect the real descriptors without mapping physical RAM. */
static int
mmu_tables_build(uint64_t *pool, unsigned pool_pages, uint64_t pool_pa,
    const struct mmu_table_spec *s, unsigned *out_l3)
{
	unsigned needed = 0;
	if (pool == 0 || s == 0 || out_l3 == 0 ||
	    !mmu_tables_range_valid(s->image_start, s->image_end) ||
	    !mmu_tables_range_valid(s->fb_start, s->fb_end)) {
		return MMU_TABLE_BAD_RANGE;
	}
	if (mmu_tables_intersects(s->image_start, s->image_end, s->fb_start, s->fb_end)) {
		return MMU_TABLE_OVERLAP;
	}
	if (pool_pages == 0 || pool_pages > MMU_NENT + 1 ||
	    (pool_pa & (MMU_PG_SIZE - 1)) != 0 ||
	    pool_pa < s->image_start || pool_pa >= s->image_end ||
	    (uint64_t)pool_pages * MMU_PG_SIZE > s->image_end - pool_pa) {
		return MMU_TABLE_BAD_POOL;
	}
	for (uint64_t blk = 0; blk < MMU_MAP_END / MMU_BLK_SIZE; blk++) {
		uint64_t lo = blk * MMU_BLK_SIZE;
		if (mmu_tables_intersects(lo, lo + MMU_BLK_SIZE, s->image_start, s->image_end) ||
		    mmu_tables_intersects(lo, lo + MMU_BLK_SIZE, s->fb_start, s->fb_end)) {
			needed++;
		}
	}
	if (needed > pool_pages - 1) {
		return MMU_TABLE_NO_SPACE;
	}

	for (unsigned i = 0; i < MMU_NENT; i++) {
		pool[i] = 0;
	}
	unsigned used = 0;
	for (uint64_t blk = 0; blk < MMU_MAP_END / MMU_BLK_SIZE; blk++) {
		uint64_t lo = blk * MMU_BLK_SIZE;
		int split = mmu_tables_intersects(lo, lo + MMU_BLK_SIZE, s->image_start, s->image_end) ||
		    mmu_tables_intersects(lo, lo + MMU_BLK_SIZE, s->fb_start, s->fb_end);
		if (!split) {
			pool[blk] = lo | MMU_DEV_FLAGS | MMU_D_BLOCK;
			continue;
		}
		uint64_t *l3 = pool + (uint64_t)(1 + used) * MMU_NENT;
		for (unsigned page = 0; page < MMU_NENT; page++) {
			uint64_t pa = lo + (uint64_t)page * MMU_PG_SIZE;
			uint64_t flags = MMU_DEV_FLAGS;
			if (pa >= s->image_start && pa < s->image_end) {
				flags = MMU_WB_FLAGS;
			} else if (pa >= s->fb_start && pa < s->fb_end) {
				flags = MMU_NC_FLAGS;
			}
			l3[page] = pa | flags | MMU_D_PAGE;
		}
		pool[blk] = (pool_pa + (uint64_t)(1 + used) * MMU_PG_SIZE) | MMU_D_TABLE;
		used++;
	}
	*out_l3 = used;
	return MMU_TABLE_OK;
}
