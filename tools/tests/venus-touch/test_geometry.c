#include "SweetTouchGeometry.h"
#include "test_support.h"

static void
expect_point(const struct sweet_touch_geometry *g, int32_t x, int32_t y,
    int32_t expected_x, int32_t expected_y, int32_t nx, int32_t ny, int edge)
{
	struct sweet_touch_point p;
	CHECK(sweet_touch_geometry_point(g, x, y, &p));
	CHECK(p.x == expected_x && p.y == expected_y);
	CHECK(p.nx == nx && p.ny == ny);
	CHECK(p.from_edge == edge);
}

static void
test_venus(void)
{
	struct sweet_touch_geometry g, native;
	struct sweet_touch_point p;
	int32_t last;
	int x, y;

	CHECK(sweet_touch_geometry_init(&g, 1440, 3200, 0));
	CHECK(g.panel_w == 1440 && g.panel_h == 3200);
	CHECK(g.logical_w == 1440 && g.logical_h == 3200);
	CHECK(g.off_x == 0 && g.off_y == 0);
	CHECK(g.edge_x == 64 && g.edge_y == 64);
	CHECK(sweet_touch_geometry_init(&native, 1440, 3200, 1));
	CHECK(native.logical_w == g.logical_w && native.logical_h == g.logical_h);
	CHECK(native.off_x == 0 && native.off_y == 0);
	expect_point(&g, 0, 0, 0, 0, 0, 0, 1);
	expect_point(&g, 1439, 0, 1439, 0, 65490, 0, 1);
	expect_point(&g, 0, 3199, 0, 3199, 0, 65515, 1);
	expect_point(&g, 1439, 3199, 1439, 3199, 65490, 65515, 1);
	expect_point(&g, 720, 1600, 720, 1600, 32768, 32768, 0);
	expect_point(&g, INT32_MIN, INT32_MIN, 0, 0, 0, 0, 1);
	expect_point(&g, INT32_MAX, INT32_MAX, 1439, 3199, 65490, 65515, 1);
	expect_point(&g, 1440, 3200, 1439, 3199, 65490, 65515, 1);
	CHECK(sweet_touch_geometry_point(&g, 63, 1600, &p) && p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 64, 1600, &p) && !p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 1375, 1600, &p) && !p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 1376, 1600, &p) && p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 720, 63, &p) && p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 720, 64, &p) && !p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 720, 3135, &p) && !p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 720, 3136, &p) && p.from_edge);
	/* Every physical pixel remains distinguishable; no flattened final quarter. */
	last = -1;
	for (x = 0; x < 1440; ++x) {
		CHECK(sweet_touch_geometry_point(&g, x, 1600, &p));
		CHECK(p.nx > last && p.nx < 65536 && p.ny == 32768);
		last = p.nx;
	}
	last = -1;
	for (y = 0; y < 3200; ++y) {
		CHECK(sweet_touch_geometry_point(&g, 720, y, &p));
		CHECK(p.ny > last && p.ny < 65536 && p.nx == 32768);
		last = p.ny;
	}
}

static void
test_apollo_regression(void)
{
	struct sweet_touch_geometry g;
	struct sweet_touch_point p;

	CHECK(sweet_touch_geometry_init(&g, 1080, 2400, 0));
	CHECK(g.logical_w == 1125 && g.logical_h == 2436);
	CHECK(g.off_x == 22 && g.off_y == 18);
	CHECK(g.edge_x == 48 && g.edge_y == 48);
	/* These values match the original arithmetic, including odd-width rounding. */
	expect_point(&g, 0, 0, 0, 0, 1281, 484, 1);
	expect_point(&g, 1079, 2399, 1079, 2399, 64137, 65024, 1);
	expect_point(&g, 540, 1200, 540, 1200, 32738, 32768, 0);
	CHECK(sweet_touch_geometry_point(&g, 47, 1200, &p) && p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 48, 1200, &p) && !p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 1031, 1200, &p) && !p.from_edge);
	CHECK(sweet_touch_geometry_point(&g, 1032, 1200, &p) && p.from_edge);
	CHECK(sweet_touch_geometry_init(&g, 1080, 2400, 1));
	CHECK(g.logical_w == 1080 && g.logical_h == 2400);
	CHECK(g.off_x == 0 && g.off_y == 0);
	expect_point(&g, 540, 1200, 540, 1200, 32768, 32768, 0);
	expect_point(&g, 1079, 2399, 1079, 2399, 65475, 65508, 1);
}

static void
test_canvas_rules_and_invalid_input(void)
{
	struct sweet_touch_geometry g = {0}, bad = {0};
	struct sweet_touch_point p;

	CHECK(!sweet_touch_geometry_init(0, 1080, 2400, 0));
	CHECK(!sweet_touch_geometry_init(&g, 0, 3200, 0));
	CHECK(!sweet_touch_geometry_init(&g, 1440, 0, 0));
	CHECK(!sweet_touch_geometry_init(&g, (uint64_t)INT32_MAX + 1, 3200, 0));
	CHECK(!sweet_touch_geometry_init(&g, 1440, UINT64_MAX, 0));
	CHECK(!sweet_touch_geometry_point(&g, 0, 0, &p));
	CHECK(!sweet_touch_geometry_point(0, 0, 0, &p));
	CHECK(sweet_touch_geometry_init(&g, 1125, 2436, 0));
	CHECK(g.logical_w == 1125 && g.logical_h == 2436);
	CHECK(g.off_x == 0 && g.off_y == 0);
	/* One oversized axis disables padding on BOTH axes, just as AppleCLCD does. */
	CHECK(sweet_touch_geometry_init(&g, 1126, 2000, 0));
	CHECK(g.logical_w == 1126 && g.logical_h == 2000 && g.off_y == 0);
	CHECK(sweet_touch_geometry_init(&g, 1000, 2437, 0));
	CHECK(g.logical_w == 1000 && g.logical_h == 2437 && g.off_x == 0);
	CHECK(sweet_touch_geometry_init(&g, 1, 1, 1));
	CHECK(g.edge_x == 0 && g.edge_y == 0);
	expect_point(&g, INT32_MAX, INT32_MIN, 0, 0, 0, 0, 0);
	CHECK(sweet_touch_geometry_init(&g, INT32_MAX, INT32_MAX, 1));
	expect_point(&g, INT32_MAX, INT32_MAX, INT32_MAX - 1, INT32_MAX - 1,
	    65535, 65535, 1);
	CHECK(!sweet_touch_geometry_point(&g, 0, 0, 0));
	bad = g;
	bad.logical_w = 1;
	CHECK(!sweet_touch_geometry_point(&bad, 0, 0, &p));
	bad = g;
	bad.off_x = INT32_MAX;
	CHECK(!sweet_touch_geometry_point(&bad, 0, 0, &p));
	bad = g;
	bad.off_y = -1;
	CHECK(!sweet_touch_geometry_point(&bad, 0, 0, &p));
	bad = g;
	bad.edge_x = INT32_MIN;
	CHECK(!sweet_touch_geometry_point(&bad, 0, 0, &p));
	bad = g;
	bad.edge_y = INT32_MAX;
	CHECK(!sweet_touch_geometry_point(&bad, 0, 0, &p));
}

int
main(void)
{
	test_venus();
	test_apollo_regression();
	test_canvas_rules_and_invalid_input();
	printf("geometry: PASS (%u checks)\n", checks);
	return 0;
}
