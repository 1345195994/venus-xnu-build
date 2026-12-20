#include "venus_fts_events.h"
#include "SweetTouchGeometry.h"
#include "test_support.h"
#include <string.h>

struct output {
	unsigned calls, mask, x[VENUS_FTS_CONTACTS], y[VENUS_FTS_CONTACTS];
	unsigned width, height, last_slot, last_x, last_y;
	int last_down;
	struct sweet_touch_geometry geometry;
	struct sweet_touch_point last_point;
};

static void
emit(void *context, unsigned slot, int down, unsigned x, unsigned y)
{
	struct output *out = context;
	unsigned bit;
	CHECK(slot < VENUS_FTS_CONTACTS);
	CHECK(down == 0 || down == 1);
	CHECK(x < out->width && y < out->height);
	bit = 1u << slot;
	if (!down) {
		CHECK(out->mask & bit);
		CHECK(x == out->x[slot] && y == out->y[slot]);
		out->mask &= ~bit;
	} else {
		CHECK(!(out->mask & bit) || x != out->x[slot] || y != out->y[slot]);
		out->mask |= bit;
		out->x[slot] = x;
		out->y[slot] = y;
	}
	CHECK(sweet_touch_geometry_point(&out->geometry, (int32_t)x, (int32_t)y,
	    &out->last_point));
	out->last_slot = slot;
	out->last_down = down;
	out->last_x = x;
	out->last_y = y;
	++out->calls;
}

static void
setup(struct venus_fts_state *state, struct output *out, unsigned w, unsigned h)
{
	memset(out, 0, sizeof(*out));
	out->width = w;
	out->height = h;
	CHECK(sweet_touch_geometry_init(&out->geometry, w, h, 0));
	CHECK(venus_fts_init(state, w, h, emit, out));
}

/* Header 13/33, ID0, type1 are observed in Recovery dmesg. Coordinates in
 * these fixtures are intentionally constructed, not claimed as a raw capture. */
static const uint8_t center[8] = {0x13, 0x01, 0xd0, 0x02, 0x64, 0, 0, 0};
static const uint8_t release0[8] = {0x33, 0x01, 0, 0, 0, 0, 0, 0};
static const uint8_t reset_event[8] = {0x03, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t error_event[8] = {0xf3, 0x06, 0, 0, 0, 0, 0, 0};
static const uint8_t noevent[8] = {0};

static unsigned
process(struct venus_fts_state *s, struct output *out, const uint8_t event[8])
{
	uint8_t before[8];
	unsigned result;
	memcpy(before, event, 8);
	result = venus_fts_process_event(s, event, 8);
	CHECK(memcmp(before, event, 8) == 0);
	CHECK(s->active_mask == out->mask);
	return result;
}

static void
test_lifetime_and_geometry(void)
{
	struct venus_fts_state s;
	struct output out;
	uint8_t event[8];
	unsigned result;
	setup(&s, &out, 1440, 3200);
	result = process(&s, &out, center);
	CHECK(result == (VENUS_FTS_CONTACT | VENUS_FTS_EMITTED));
	CHECK(out.calls == 1 && out.last_slot == 0 && out.last_down == 1);
	CHECK(out.last_x == 720 && out.last_y == 1600);
	CHECK(out.last_point.nx == 32768 && out.last_point.ny == 32768);
	CHECK(!out.last_point.from_edge);
	memcpy(event, center, 8);
	event[0] = 0x23;
	CHECK(process(&s, &out, event) == (VENUS_FTS_CONTACT | VENUS_FTS_IGNORED));
	CHECK(out.calls == 1);
	event[2] = 0xd1;
	CHECK(process(&s, &out, event) & VENUS_FTS_EMITTED);
	CHECK(out.calls == 2 && out.last_x == 721 && out.last_y == 1600);
	CHECK(process(&s, &out, noevent) == VENUS_FTS_NOEVENT);
	CHECK(out.mask == 1 && out.calls == 2); /* An empty FIFO is not all-fingers-up. */
	memcpy(event, release0, 8);
	event[1] = 0x09; /* Unsupported type still releases a known ordinary slot. */
	event[2] = event[3] = event[4] = 0xff;
	result = process(&s, &out, event);
	CHECK(result & VENUS_FTS_UNSUPPORTED);
	CHECK(result & VENUS_FTS_EMITTED);
	CHECK(out.calls == 3 && out.mask == 0 && out.last_down == 0);
	CHECK(out.last_x == 721 && out.last_y == 1600);
	CHECK(!(process(&s, &out, event) & VENUS_FTS_EMITTED));
	CHECK(out.calls == 3);
	/* Source uses the same enter handler for motion: first seen motion is contact. */
	memcpy(event, center, 8);
	event[0] = 0x23;
	event[1] = 0x31;
	CHECK(process(&s, &out, event) & VENUS_FTS_EMITTED);
	CHECK(out.mask == 8 && out.last_slot == 3 && out.last_down == 1);
	CHECK(venus_fts_release_all(&s) == 1 && out.mask == 0);
}

static void
test_packet_bits_and_ranges(void)
{
	struct venus_fts_state s;
	struct output out;
	uint8_t event[8] = {0x1f, 0x91, 0x9f, 0xf5, 0xc7, 0, 0, 0xc0};
	unsigned result, remaining, bits;
	setup(&s, &out, 1440, 3200);
	CHECK(venus_fts_remaining(event, 8, &remaining) && remaining == 0);
	CHECK(process(&s, &out, event) & VENUS_FTS_EMITTED);
	CHECK(out.last_slot == 9 && out.last_x == 1439 && out.last_y == 3199);
	CHECK(out.last_point.nx == 65490 && out.last_point.ny == 65515);
	CHECK(out.last_point.from_edge);
	/* Asymmetric raw value makes an unintended transpose visible. */
	event[0] = 0x23;
	event[2] = 0x23; event[3] = 0xc1; event[4] = 0xab;
	CHECK(process(&s, &out, event) & VENUS_FTS_EMITTED);
	CHECK(out.last_x == 291 && out.last_y == 2748);
	/* The values equal to sample counts are clamped to the last pixel. */
	event[2] = 0xa0; event[3] = 0x05; event[4] = 0xc8;
	result = process(&s, &out, event);
	CHECK((result & (VENUS_FTS_CLAMPED | VENUS_FTS_EMITTED)) ==
	    (VENUS_FTS_CLAMPED | VENUS_FTS_EMITTED));
	CHECK(out.last_x == 1439 && out.last_y == 3199);
	event[2] = event[3] = event[4] = 0xff;
	CHECK(process(&s, &out, event) & VENUS_FTS_CLAMPED);
	CHECK(out.last_x == 1439 && out.last_y == 3199);
	CHECK(venus_fts_release_all(&s) == 1);
	for (bits = 0; bits < 4; ++bits) {
		memcpy(event, center, 8);
		event[0] = (uint8_t)(0x13 | (bits << 2));
		CHECK(process(&s, &out, event) & VENUS_FTS_EMITTED);
		event[0] = (uint8_t)(0x23 | (bits << 2));
		event[2] = 0xd2;
		CHECK(process(&s, &out, event) & VENUS_FTS_EMITTED);
		event[0] = (uint8_t)(0x33 | (bits << 2));
		CHECK(process(&s, &out, event) & VENUS_FTS_EMITTED);
	}
	setup(&s, &out, 4096, 4096);
	memcpy(event, center, 8);
	event[2] = event[3] = event[4] = 0xff;
	result = process(&s, &out, event);
	CHECK(!(result & VENUS_FTS_CLAMPED));
	CHECK(out.last_x == 4095 && out.last_y == 4095);
	CHECK(venus_fts_release_all(&s) == 1);
}

static void
test_types_ids_reset_and_errors(void)
{
	struct venus_fts_state s;
	struct output out;
	uint8_t event[8];
	unsigned type, slot, result, before;
	setup(&s, &out, 1440, 3200);
	for (type = 0; type < 16; ++type) {
		memcpy(event, center, 8);
		event[1] = (uint8_t)type;
		result = process(&s, &out, event);
		if (type == 1 || type == 2) {
			CHECK(result & VENUS_FTS_EMITTED);
			CHECK(s.active_mask == 1);
			CHECK(venus_fts_release_all(&s) == 1);
		} else {
			CHECK(result & VENUS_FTS_UNSUPPORTED);
			CHECK(!(result & VENUS_FTS_EMITTED) && s.active_mask == 0);
		}
	}
	CHECK(process(&s, &out, center) & VENUS_FTS_EMITTED);
	memcpy(event, center, 8); event[0] = 0x23; event[1] = 0x05; /* hover */
	CHECK(process(&s, &out, event) & VENUS_FTS_EMITTED);
	CHECK(out.last_down == 0 && out.mask == 0);
	CHECK(process(&s, &out, center) & VENUS_FTS_EMITTED);
	event[1] = 0x04; /* palm policy is explicit, never a new finger down. */
	CHECK(process(&s, &out, event) & VENUS_FTS_UNSUPPORTED);
	CHECK(out.last_down == 0 && out.mask == 0);
	for (slot = 0; slot < 10; ++slot) {
		memcpy(event, center, 8); event[1] = (uint8_t)((slot << 4) | 1);
		CHECK(process(&s, &out, event) & VENUS_FTS_EMITTED);
	}
	CHECK(s.active_mask == 0x3ff && out.mask == 0x3ff);
	before = out.calls;
	for (slot = 10; slot < 16; ++slot) {
		event[1] = (uint8_t)((slot << 4) | 1);
		CHECK(process(&s, &out, event) == (VENUS_FTS_MALFORMED | VENUS_FTS_BAD_ID));
	}
	CHECK(out.calls == before && out.mask == 0x3ff);
	CHECK(process(&s, &out, reset_event) == (VENUS_FTS_RESET | VENUS_FTS_EMITTED));
	CHECK(out.calls == before + 10 && out.mask == 0);
	CHECK(process(&s, &out, reset_event) == VENUS_FTS_RESET);
	CHECK(venus_fts_release_all(&s) == 0);
	CHECK(process(&s, &out, center) & VENUS_FTS_EMITTED);
	CHECK(process(&s, &out, error_event) == (VENUS_FTS_ERROR | VENUS_FTS_EMITTED));
	CHECK(out.mask == 0 && out.last_down == 0);
	CHECK(process(&s, &out, error_event) == VENUS_FTS_ERROR);
}

static void
test_ignored_records_and_extensions(void)
{
	struct venus_fts_state s;
	struct output out;
	uint8_t report[8] = {0x43, 0, 0, 0, 0, 0, 0, 0};
	uint8_t extension[8] = {0x53, 0x02, 0x18, 0, 0, 0, 0, 0};
	unsigned processed;
	setup(&s, &out, 1440, 3200);
	CHECK(process(&s, &out, report) == VENUS_FTS_IGNORED);
	report[0] = 0xe3;
	CHECK(process(&s, &out, report) == VENUS_FTS_IGNORED);
	report[0] = 0x53; report[1] = 2; report[2] = 1; /* ordinary gesture */
	CHECK(process(&s, &out, report) == VENUS_FTS_IGNORED);
	CHECK(out.calls == 0);
	CHECK(venus_fts_process_batch(&s, extension, 8, &processed) == VENUS_FTS_IGNORED);
	CHECK(processed == 1 && s.skip_extension == 1);
	/* Continuation deliberately resembles a perfect center press. No contact may emit. */
	CHECK(venus_fts_process_batch(&s, center, 8, &processed) == VENUS_FTS_IGNORED);
	CHECK(processed == 1 && out.calls == 0 && s.skip_extension == 0);
	CHECK(process(&s, &out, center) & VENUS_FTS_EMITTED);
	CHECK(process(&s, &out, extension) == VENUS_FTS_IGNORED);
	CHECK(venus_fts_release_all(&s) == 1 && s.skip_extension == 0);
	CHECK(process(&s, &out, reset_event) == VENUS_FTS_RESET);
}

static void
test_remaining_and_invalid_envelopes(void)
{
	struct venus_fts_state s;
	struct output out;
	uint8_t event[8] = {0x43, 0, 0, 0, 0, 0, 0, 0};
	uint8_t huge[264] = {0};
	unsigned byte, remaining = 99, processed = 99, before;
	setup(&s, &out, 1440, 3200);
	for (byte = 0; byte < 256; ++byte) {
		event[7] = (uint8_t)byte;
		CHECK(venus_fts_remaining(event, 8, &remaining));
		CHECK(remaining == (byte & 31));
	}
	event[0] = 0;
	CHECK(venus_fts_remaining(event, 8, &remaining) && remaining == 31);
	remaining = 99;
	CHECK(!venus_fts_remaining(event, 7, &remaining) && remaining == 99);
	CHECK(!venus_fts_remaining(event, 9, &remaining) && remaining == 99);
	CHECK(!venus_fts_remaining(0, 8, &remaining));
	CHECK(!venus_fts_remaining(event, 8, 0));
	CHECK(process(&s, &out, center) & VENUS_FTS_EMITTED);
	before = out.calls;
	CHECK(venus_fts_process_event(&s, center, 7) == VENUS_FTS_MALFORMED);
	CHECK(venus_fts_process_event(&s, center, 9) == VENUS_FTS_MALFORMED);
	CHECK(venus_fts_process_event(&s, 0, 8) == VENUS_FTS_MALFORMED);
	CHECK(venus_fts_process_event(0, center, 8) == VENUS_FTS_MALFORMED);
	CHECK(venus_fts_process_batch(&s, 0, 8, &processed) == VENUS_FTS_MALFORMED);
	CHECK(processed == 0);
	CHECK(venus_fts_process_batch(&s, huge, 0, &processed) == VENUS_FTS_MALFORMED);
	CHECK(venus_fts_process_batch(&s, huge, 15, &processed) == VENUS_FTS_MALFORMED);
	CHECK(venus_fts_process_batch(&s, huge, 264, &processed) == VENUS_FTS_MALFORMED);
	CHECK(venus_fts_process_batch(&s, huge, 16, &processed) == VENUS_FTS_MALFORMED);
	CHECK(out.calls == before && out.mask == 1 && processed == 0);
	memcpy(event, center, 8); event[0] = 0x10; /* invalid contact low bits */
	CHECK(process(&s, &out, event) == VENUS_FTS_MALFORMED);
	CHECK(out.calls == before && out.mask == 1);
	CHECK(venus_fts_release_all(&s) == 1 && out.mask == 0);
	CHECK(!venus_fts_init(0, 1440, 3200, emit, &out));
	CHECK(!venus_fts_init(&s, 0, 3200, emit, &out));
	CHECK(venus_fts_process_event(&s, center, 8) == VENUS_FTS_MALFORMED);
	CHECK(!venus_fts_init(&s, 1440, 0, emit, &out));
	CHECK(!venus_fts_init(&s, 4097, 3200, emit, &out));
	CHECK(!venus_fts_init(&s, 1440, 4097, emit, &out));
	CHECK(!venus_fts_init(&s, 1440, 3200, 0, &out));
	CHECK(venus_fts_release_all(&s) == 0);
}

static void
test_batch_order_and_stop(void)
{
	struct venus_fts_state s;
	struct output out;
	uint8_t batch[256] = {0};
	unsigned processed, result, i;
	setup(&s, &out, 1440, 3200);
	memcpy(batch, center, 8); batch[7] = 2;
	memcpy(batch + 8, reset_event, 8);
	memcpy(batch + 16, center, 8); batch[17] = 0x11;
	result = venus_fts_process_batch(&s, batch, 24, &processed);
	CHECK(result & VENUS_FTS_RESET);
	CHECK(processed == 2 && out.calls == 2 && out.mask == 0);
	memcpy(batch + 8, error_event, 8);
	result = venus_fts_process_batch(&s, batch, 24, &processed);
	CHECK(result & VENUS_FTS_ERROR);
	CHECK(processed == 2 && out.calls == 4 && out.mask == 0);
	/* Bad ID is ignored in sequence; a later ordinary leave is not lost. */
	memcpy(batch + 8, center, 8); batch[9] = 0xf1;
	memcpy(batch + 16, release0, 8);
	result = venus_fts_process_batch(&s, batch, 24, &processed);
	CHECK(result & VENUS_FTS_BAD_ID);
	CHECK(processed == 3 && out.calls == 6 && out.mask == 0);
	/* A no-event record terminates the drain without releasing a live finger. */
	memcpy(batch + 8, noevent, 8);
	result = venus_fts_process_batch(&s, batch, 24, &processed);
	CHECK(result & VENUS_FTS_NOEVENT);
	CHECK(processed == 2 && out.mask == 1);
	CHECK(venus_fts_release_all(&s) == 1);
	memset(batch, 0, sizeof(batch));
	memcpy(batch, center, 8); batch[7] = 31;
	for (i = 1; i < 32; ++i) {
		batch[i * 8] = 0x43;
	}
	result = venus_fts_process_batch(&s, batch, sizeof(batch), &processed);
	CHECK(result & VENUS_FTS_EMITTED);
	CHECK(processed == 32 && out.mask == 1);
	CHECK(venus_fts_release_all(&s) == 1);
}

static uint32_t
random_word(uint32_t *value)
{
	*value = *value * 1664525u + 1013904223u;
	return *value;
}

static void
test_arbitrary_input_invariants(void)
{
	struct venus_fts_state s;
	struct output out;
	uint32_t random = 0x19446143u;
	uint8_t event[8];
	unsigned iteration, i;
	setup(&s, &out, 1440, 3200);
	for (iteration = 0; iteration < 30000; ++iteration) {
		for (i = 0; i < 8; ++i) {
			event[i] = (uint8_t)(random_word(&random) >> 24);
		}
		(void)process(&s, &out, event);
		CHECK((s.active_mask & ~0x3ffu) == 0);
		if ((iteration % 97) == 0) {
			(void)venus_fts_release_all(&s);
			CHECK(s.active_mask == 0 && out.mask == 0 && s.skip_extension == 0);
		}
	}
	(void)venus_fts_release_all(&s);
	CHECK(out.mask == 0);
}

int
main(void)
{
	test_lifetime_and_geometry();
	test_packet_bits_and_ranges();
	test_types_ids_reset_and_errors();
	test_ignored_records_and_extensions();
	test_remaining_and_invalid_envelopes();
	test_batch_order_and_stop();
	test_arbitrary_input_invariants();
	printf("fts events: PASS (%u checks)\n", checks);
	return 0;
}
