#define VENUS_TOUCH_HOST_TEST 1
#include <assert.h>
#include <string.h>
#include <stdlib.h>
#include "venus_touch.c"

/* The actual driver is compiled into this TU. This model checks access
 * boundaries, transfer lengths/packing, partial RX, deadlines and stop
 * behavior. It does not claim to model undocumented GENI electrical state. */
static uint32_t gcc_regs[VT_GCC_SIZE / 4u];
static uint32_t tlmm_regs[VT_TLMM_SIZE / 4u];
static uint32_t se_regs[VT_SE_SIZE / 4u];
static uint64_t now_ns, sleep_deadline, hid_ready_at, scan_started_at;
static unsigned se_reads, se_writes, writes, aborts, scans, resets;
static unsigned thread_starts, terminated, hid_count, tests;
static unsigned avdd_writes, fb_reads, sysinfo_reads, fifo_reads;
static uint64_t reset_low_at, avdd_enabled_at;
static bool reset_low_seen, avdd_enable_seen;
static unsigned opcode, expected, position, reply_size, reply_position;
static unsigned queued, queue_position;
static uint8_t last_command[256], reply[256], event_queue[256];
static uint8_t model_id[2];
static bool stall_tx, corrupt_rx_count, corrupt_rx_last, rcg_stall;
static bool scan_error, reset_pending;
static bool suppress_ready, invalid_sysinfo, avdd_cfg_ignored, avdd_out_ignored;
static bool avdd_pad_stuck_low, reset_pad_stuck_low, reset_pad_stuck_high;
static bool reset_cfg_unreadable_at_release, reset_io_unreadable_at_release;
static bool reset_config_changed_at_release, reset_raised_at_release;
static int boot_venus, boot_enabled, boot_stage, boot_reset, boot_avdd, boot_vdd;
static int boot_seconds, boot_poll;
static bool boot_stage_present, boot_seconds_present, boot_poll_present;
static unsigned power_calls, power_votes;
static int power_error;
static bool hid_closed, freeze_event_time, custom_scan;
static unsigned hid_ready_checks, close_at_ready_check, event_sleeps;
static uint16_t hid_retained_mask;
static uint8_t scan_events[256];
static unsigned scan_queued, event_fifo_reads, fifo_loop_indices[1024];
static unsigned commands, force_defaults, fail_command;
enum model_command_fault { MODEL_NO_FAULT, MODEL_STALL_TX, MODEL_RX_COUNT,
    MODEL_PARTIAL_RX, MODEL_BUSY_AFTER_TX };
static enum model_command_fault command_fault;
static void (*event_sleep_hook)(void);
struct test_hid_event { int slot, down, x, y; uint64_t at; };
static struct test_hid_event hid_events[256];

static uint32_t *
reg_address(vm_offset_t base, uint32_t off)
{
	assert((off & 3u) == 0);
	if (base == VT_GCC_PA) { assert(off < VT_GCC_SIZE); return &gcc_regs[off / 4u]; }
	if (base == VT_TLMM_PA) { assert(off < VT_TLMM_SIZE); return &tlmm_regs[off / 4u]; }
	assert(base == VT_SE_PA && off < VT_SE_SIZE);
	return &se_regs[off / 4u];
}

static void
assert_se_clock_precondition(void)
{
	assert((gcc_regs[VT_GCC_VOTE / 4u] & VT_VOTES) == VT_VOTES);
	assert(vt_branch_ready(gcc_regs[VT_M_AHB_CBCR / 4u], true));
	assert(vt_branch_ready(gcc_regs[VT_S_AHB_CBCR / 4u], true));
	assert(vt_branch_ready(gcc_regs[VT_SE_CBCR / 4u], false));
}

static void
set_reply(void)
{
	memset(reply, 0, sizeof(reply));
	reply_size = expected;
	reply_position = 0;
	assert(expected <= sizeof(reply));
	if (last_command[0] == 0xfb) {
		fb_reads++;
		assert(expected == 3 && last_command[1] == 0x20);
		reply[1] = model_id[0]; reply[2] = model_id[1];
	} else if (last_command[0] == 0xa7) {
		sysinfo_reads++;
		assert(expected == 209 && last_command[1] == 0 && last_command[2] == 0);
		reply[1] = invalid_sysinfo ? 0u : 0xa5u; reply[2] = 1;
		reply[17] = 0x84; reply[21] = 0x48;
		reply[81] = 0x7f; reply[82] = 0x0c;
		reply[83] = 0x9f; reply[84] = 0x05;
		reply[85] = 16; reply[86] = 36;
	} else if (last_command[0] == 0x87) {
		fifo_reads++;
		if (scans) {
			if (event_fifo_reads < sizeof(fifo_loop_indices) / sizeof(fifo_loop_indices[0])) {
				fifo_loop_indices[event_fifo_reads] = event_sleeps;
			}
			event_fifo_reads++;
		}
		assert((expected - 1u) % 8u == 0);
		if (reset_pending) {
			if (!suppress_ready) { reply[1] = 0x03; }
			reset_pending = false;
		} else if (queue_position < queued) {
			unsigned n = expected - 1u;
			assert(n <= queued - queue_position);
			memcpy(reply + 1u, event_queue + queue_position, n);
			queue_position += n;
		}
	} else {
		assert(!"unexpected ST command");
	}
}

uint32_t
venus_test_mmio_read(vm_offset_t base, uint32_t off)
{
	if (base == VT_TLMM_PA) {
		unsigned pin = off / 0x1000u;
		if (pin == 22u && vt.avdd && vt.reset_held && vt.spi_ready) {
			if (off % 0x1000u == 0u && reset_cfg_unreadable_at_release) { return 0xffffffffu; }
			if (off % 0x1000u == 4u && reset_io_unreadable_at_release) { return 0xffffffffu; }
			if (off % 0x1000u == 4u && reset_raised_at_release) { return VT_PIN_IN | VT_PIN_OUT; }
			if (off % 0x1000u == 0u && reset_config_changed_at_release) {
				return tlmm_regs[off / 4u] & ~VT_PIN_OE;
			}
		}
		if (off % 0x1000u == 4u) {
			uint32_t cfg = tlmm_regs[VT_PIN_CFG(pin) / 4u];
			uint32_t io = tlmm_regs[off / 4u];
			if ((cfg & (VT_PIN_FUNC_MASK | VT_PIN_OE)) == VT_PIN_OE) {
				/* IN is read-only and reflects the driven pad, not a written
				 * copy of bit0. Fault injection can keep the physical pad low. */
				io = (io & ~VT_PIN_IN) | ((io & VT_PIN_OUT) ? VT_PIN_IN : 0u);
				if ((pin == 132u && avdd_pad_stuck_low) ||
				    (pin == 22u && reset_pad_stuck_low)) { io &= ~VT_PIN_IN; }
				if (pin == 22u && reset_pad_stuck_high) { io |= VT_PIN_IN; }
			}
			return io;
		}
	}
	if (base == VT_WRAP_PA) {
		assert_se_clock_precondition();
		assert(off == 4u);
		return 0x30000000u;
	}
	if (base == VT_SE_PA) {
		assert_se_clock_precondition();
		se_reads++;
		if (off == VT_M_IRQ && commands == fail_command &&
		    command_fault == MODEL_PARTIAL_RX && opcode == VT_RX_ONLY && reply_position >= 4u) {
			return 2u; /* Inject a transport error after one delivered FIFO word. */
		}
		if (off == VT_RX_STATUS && opcode == VT_RX_ONLY && reply_position < reply_size) {
			if (corrupt_rx_count || (commands == fail_command && command_fault == MODEL_RX_COUNT)) { return 17u; }
			if (commands == fail_command && command_fault == MODEL_PARTIAL_RX) { return 1u; }
			unsigned left = reply_size - reply_position;
			unsigned words = (left + 3u) / 4u;
			if (words > 16u) { return 16u; }
			unsigned valid = left % 4u;
			if (corrupt_rx_last && valid) { valid = 4u; }
			return words | VT_RX_LAST | (valid << 28);
		}
		if (off == VT_RX_FIFO) {
			uint32_t value = 0;
			assert(opcode == VT_RX_ONLY && reply_position < reply_size);
			for (unsigned b = 0; b < 4u && reply_position < reply_size; ++b) {
				value |= (uint32_t)reply[reply_position++] << (8u * b);
			}
			if (reply_position == reply_size) {
				se_regs[VT_M_IRQ / 4u] = VT_DONE | VT_RX_EVENTS;
				se_regs[VT_STATUS / 4u] = 0;
				se_regs[VT_RX_STATUS / 4u] = 0;
			}
			return value;
		}
	}
	return *reg_address(base, off);
}

void
venus_test_mmio_write(vm_offset_t base, uint32_t off, uint32_t value)
{
	writes++;
	if (base == VT_GCC_PA) {
		assert(off == VT_GCC_VOTE || off == VT_RCG_CFG || off == VT_RCG);
		if (off == VT_GCC_VOTE) {
			assert((value & ~(VT_VOTES)) == (gcc_regs[off / 4u] & ~(VT_VOTES)));
			gcc_regs[VT_M_AHB_CBCR / 4u] = VT_HWCG | VT_CLK_OFF;
			gcc_regs[VT_S_AHB_CBCR / 4u] = VT_HWCG | VT_CLK_OFF;
			gcc_regs[VT_SE_CBCR / 4u] = 1;
		}
		if (off == VT_RCG && !rcg_stall) { value &= ~VT_RCG_UPDATE; }
	} else if (base == VT_TLMM_PA) {
		unsigned pin = off / 0x1000u;
		assert((pin >= 48u && pin <= 51u && off % 0x1000u == 0) ||
		    (pin == 22u && vt.stage == 3 && vt.reset == 1) ||
		    (pin == 132u && vt.avdd == 1u && vt.stage == 3u && vt.reset == 1u));
		if (pin == 132u) {
			avdd_writes++;
			/* No AVDD write until reset is actually a GPIO low output. */
			assert((tlmm_regs[VT_PIN_CFG(22) / 4u] & (VT_PIN_OE | VT_PIN_FUNC_MASK)) == VT_PIN_OE);
			assert(!(tlmm_regs[VT_PIN_IO(22) / 4u] & VT_PIN_OUT));
			assert(reset_low_seen);
			if (off % 0x1000u == 0u) {
				assert(tlmm_regs[VT_PIN_IO(132) / 4u] & VT_PIN_OUT || avdd_out_ignored);
				if (avdd_cfg_ignored) { return; }
			}
			if (off % 0x1000u == 4u && avdd_out_ignored) { return; }
		}
		if (pin >= 48u && pin <= 51u && vt.avdd) {
			assert(avdd_enable_seen && now_ns - avdd_enabled_at >= 15000000ull);
			assert(!(tlmm_regs[VT_PIN_IO(22) / 4u] & VT_PIN_OUT));
		}
		if (pin == 22u && off % 0x1000u == 4u && (value & VT_PIN_OUT)) {
			assert(reset_low_seen && now_ns - reset_low_at >= 10000000ull);
			if (vt.avdd) { assert(avdd_enable_seen && now_ns - avdd_enabled_at >= 15000000ull); }
			resets++;
			reset_pending = true;
		}
	} else {
		assert(base == VT_SE_PA);
		assert_se_clock_precondition();
		se_writes++;
		if (off == VT_M_IRQ_CLEAR) {
			if (commands == fail_command && command_fault == MODEL_BUSY_AFTER_TX &&
			    opcode == VT_TX_ONLY && value == 0xffffffffu &&
			    (se_regs[VT_M_IRQ / 4u] & VT_DONE)) {
				/* The header completed. Another owner appears before RX entry. */
				se_regs[VT_STATUS / 4u] = VT_ACTIVE;
			}
			se_regs[VT_M_IRQ / 4u] &= ~value;
		}
		if (off == VT_FORCE_DEFAULT) { force_defaults++; }
		if (off == VT_M_CTRL && value == VT_ABORT) {
			aborts++;
			se_regs[VT_STATUS / 4u] = 0;
			opcode = 0;
		}
		if (off == VT_M_CMD) {
			commands++;
			opcode = value >> VT_OPCODE_SHIFT;
			assert(opcode == VT_TX_ONLY || opcode == VT_RX_ONLY);
			expected = se_regs[(opcode == VT_TX_ONLY ? VT_SPI_TX_LEN : VT_SPI_RX_LEN) / 4u];
			position = 0;
			se_regs[VT_STATUS / 4u] = 1;
			se_regs[VT_M_IRQ / 4u] = opcode == VT_TX_ONLY ? VT_TX_EVENT : VT_RX_EVENTS;
			if (opcode == VT_RX_ONLY) { set_reply(); }
		}
		if (off == VT_TX_FIFO) {
			assert(opcode == VT_TX_ONLY && expected <= sizeof(last_command));
			for (unsigned b = 0; b < 4u && position < expected; ++b) {
				last_command[position++] = (uint8_t)(value >> (8u * b));
			}
			if (position == expected && !stall_tx &&
			    !(commands == fail_command && command_fault == MODEL_STALL_TX)) {
				se_regs[VT_M_IRQ / 4u] = VT_DONE | VT_TX_EVENT;
				se_regs[VT_STATUS / 4u] = 0;
				if (last_command[0] == 0xa0) {
					assert(expected == 3 && last_command[1] == 0 && last_command[2] == 1);
					scans++;
					scan_started_at = now_ns;
					const uint8_t healthy[] = {0x13,1,100,0x80,12,0,0,2,
					    0x23,1,110,0x20,13,0,0,1, 0x33,1,0,0,0,0,0,0};
					const uint8_t fault[] = {0x13,1,100,0x80,12,0,0,1,
					    0xf3,0,0,0,0,0,0,0};
					queued = custom_scan ? scan_queued : (scan_error ? sizeof(fault) : sizeof(healthy));
					memcpy(event_queue, custom_scan ? scan_events : (scan_error ? fault : healthy), queued);
					queue_position = 0;
				}
			}
		}
	}
	*reg_address(base, off) = value;
	if (base == VT_TLMM_PA) {
		unsigned pin = off / 0x1000u;
		uint32_t cfg = tlmm_regs[VT_PIN_CFG(pin) / 4u];
		uint32_t io = tlmm_regs[VT_PIN_IO(pin) / 4u];
		if ((cfg & (VT_PIN_OE | VT_PIN_FUNC_MASK)) == VT_PIN_OE) {
			if (pin == 22u && !(io & VT_PIN_OUT) && !reset_low_seen) {
				reset_low_seen = true; reset_low_at = now_ns;
			}
			if (pin == 132u && (io & VT_PIN_OUT) && !avdd_enable_seen) {
				avdd_enable_seen = true; avdd_enabled_at = now_ns;
			}
		}
	}
}

vm_offset_t ml_io_map(vm_offset_t pa, vm_size_t size)
{
	assert((pa == VT_GCC_PA && size == VT_GCC_SIZE) ||
	    (pa == VT_TLMM_PA && size == VT_TLMM_SIZE) ||
	    (pa == VT_SE_PA && size == VT_SE_SIZE) ||
	    (pa == VT_WRAP_PA && size == VT_WRAP_SIZE));
	return pa;
}
void clock_interval_to_deadline(unsigned n, unsigned scale, uint64_t *d) { *d = now_ns + (uint64_t)n * scale; }
uint64_t mach_absolute_time(void) { return now_ns; }
int assert_wait_deadline(void *chan, int opts, uint64_t d) { (void)chan; (void)opts; sleep_deadline = d; return 0; }
void thread_block(void *cont)
{
	(void)cont;
	if (sleep_deadline > now_ns && !(freeze_event_time && scans)) { now_ns = sleep_deadline; }
	if (scans && !terminated) {
		event_sleeps++;
		if (event_sleep_hook) { event_sleep_hook(); }
	}
}
void delay(unsigned us) { if (!(freeze_event_time && scans)) { now_ns += (uint64_t)us * 1000u; } }
/* 0224 calls the kernel DVFS notifier from the real touch path; the host
 * transport harness has no DVFS worker and only needs the link dependency. */
void venus_dvfs_bump(void) { }
thread_t current_thread(void) { return 1; }
void thread_deallocate(thread_t t) { (void)t; }
kern_return_t thread_terminate(thread_t t) { (void)t; terminated++; return 0; }
kern_return_t kernel_thread_start(void (*fn)(void *, wait_result_t), void *arg, thread_t *t)
{ (void)fn; (void)arg; thread_starts++; *t = 1; return 0; }
int PE_parse_boot_argn(const char *name, void *value, int size)
{
	assert(size == 4);
	if (!strcmp(name, "venus")) { memcpy(value, &boot_venus, 4); return 1; }
	if (!strcmp(name, "venustouch")) { memcpy(value, &boot_enabled, 4); return 1; }
	if (!strcmp(name, "venustouchstage") && (boot_stage || boot_stage_present)) { memcpy(value, &boot_stage, 4); return 1; }
	if (!strcmp(name, "venustouchreset") && boot_reset) { memcpy(value, &boot_reset, 4); return 1; }
	if (!strcmp(name, "venustouchavdd") && boot_avdd) { memcpy(value, &boot_avdd, 4); return 1; }
	if (!strcmp(name, "venustouchvdd") && boot_vdd) { memcpy(value, &boot_vdd, 4); return 1; }
	if (!strcmp(name, "venustouchseconds") && boot_seconds_present) { memcpy(value, &boot_seconds, 4); return 1; }
	if (!strcmp(name, "venustouchpoll") && boot_poll_present) { memcpy(value, &boot_poll, 4); return 1; }
	return 0;
}
int sweet_hid_touch_ready(void)
{
	hid_ready_checks++;
	if (close_at_ready_check && hid_ready_checks == close_at_ready_check) { hid_closed = true; }
	return now_ns >= hid_ready_at && !hid_closed;
}
void sweet_hid_touch(int slot, int down, int x, int y)
{
	assert(slot >= 0 && slot < 10);
	uint16_t bit = (uint16_t)(1u << slot);
	if (down) { hid_retained_mask |= bit; } else { hid_retained_mask &= (uint16_t)~bit; }
	assert(hid_count < sizeof(hid_events) / sizeof(hid_events[0]));
	hid_events[hid_count++] = (struct test_hid_event){slot, down, x, y, now_ns};
}

int venus_rpmh_touch(unsigned vote)
{
	power_calls++;
	power_votes += vote;
	assert(vote <= 1u && vt.vdd == vote + 1u);
	if (vote) {
		assert(reset_low_seen && vt.reset_held && !avdd_enable_seen && !vt.transfers);
	} else {
		assert(writes == 0 && !reset_low_seen && !vt.transfers);
	}
	return power_error;
}

static void
reset_model(unsigned stage, bool clocks_on)
{
	memset(&vt, 0, sizeof(vt)); memset(gcc_regs, 0, sizeof(gcc_regs));
	memset(tlmm_regs, 0, sizeof(tlmm_regs)); memset(se_regs, 0, sizeof(se_regs));
	now_ns = sleep_deadline = hid_ready_at = scan_started_at = 0;
	se_reads = se_writes = writes = aborts = scans = resets = 0;
	thread_starts = terminated = hid_count = queued = queue_position = 0;
	opcode = expected = position = reply_size = reply_position = 0;
	stall_tx = corrupt_rx_count = corrupt_rx_last = rcg_stall = false;
	scan_error = reset_pending = false;
	suppress_ready = invalid_sysinfo = avdd_cfg_ignored = avdd_out_ignored = false;
	avdd_pad_stuck_low = reset_pad_stuck_low = reset_pad_stuck_high = false;
	reset_cfg_unreadable_at_release = reset_io_unreadable_at_release = false;
	reset_config_changed_at_release = reset_raised_at_release = false;
	avdd_writes = fb_reads = sysinfo_reads = fifo_reads = 0;
	reset_low_at = avdd_enabled_at = 0;
	reset_low_seen = avdd_enable_seen = false;
	boot_venus = boot_enabled = boot_stage = boot_reset = boot_avdd = boot_vdd = 0;
	boot_seconds = boot_poll = 0;
	boot_stage_present = boot_seconds_present = boot_poll_present = false;
	hid_closed = freeze_event_time = custom_scan = false;
	hid_ready_checks = close_at_ready_check = event_sleeps = 0;
	hid_retained_mask = 0;
	scan_queued = event_fifo_reads = commands = force_defaults = fail_command = 0;
	command_fault = MODEL_NO_FAULT;
	event_sleep_hook = NULL;
	memset(scan_events, 0, sizeof(scan_events));
	memset(fifo_loop_indices, 0, sizeof(fifo_loop_indices));
	power_calls = power_votes = 0; power_error = 0;
	model_id[0] = 0x36; model_id[1] = 0x40;
	vt.stage = stage; vt.start_delay = 20; vt.div = 4; vt.poll_ms = 100; vt.seconds = 30;
	gcc_regs[VT_GCC_VOTE / 4u] = 1u << 5; /* unrelated vote must survive */
	gcc_regs[VT_M_AHB_CBCR / 4u] = VT_CLK_OFF;
	gcc_regs[VT_S_AHB_CBCR / 4u] = VT_CLK_OFF;
	gcc_regs[VT_SE_CBCR / 4u] = VT_CLK_OFF;
	gcc_regs[VT_RCG_CFG / 4u] = 0x101; /* previous PLL parent */
	if (clocks_on) {
		gcc_regs[VT_GCC_VOTE / 4u] |= VT_VOTES;
		gcc_regs[VT_M_AHB_CBCR / 4u] = VT_CLK_OFF | VT_HWCG;
		gcc_regs[VT_S_AHB_CBCR / 4u] = VT_CLK_OFF | VT_HWCG;
		gcc_regs[VT_SE_CBCR / 4u] = 1;
	}
	se_regs[VT_FW_REV / 4u] = 0x101;
	se_regs[VT_HW0 / 4u] = se_regs[VT_HW1 / 4u] = (32u << 24) | (16u << 16);
	tlmm_regs[VT_PIN_CFG(22) / 4u] = VT_PIN_OE;
	tlmm_regs[VT_PIN_IO(22) / 4u] = VT_PIN_OUT;
	tlmm_regs[VT_PIN_CFG(132) / 4u] = VT_PIN_OE;
	tlmm_regs[VT_PIN_IO(132) / 4u] = VT_PIN_OUT;
	tlmm_regs[VT_PIN_IO(23) / 4u] = VT_PIN_IN;
}

static void
passed(const char *name)
{
	tests++;
	fprintf(stderr, "PASS %s\n", name);
}

static void
prepare_avdd_handoff(void)
{
	reset_model(3u, false);
	vt.reset = vt.avdd = 1u;
	/* Actual run144 handoff: inputs, pull-down, OUT latch and pad low. */
	tlmm_regs[VT_PIN_CFG(22) / 4u] = 1u;
	tlmm_regs[VT_PIN_IO(22) / 4u] = 0;
	tlmm_regs[VT_PIN_CFG(132) / 4u] = 1u;
	tlmm_regs[VT_PIN_IO(132) / 4u] = 0;
}

static void
make_touch(uint8_t *event, unsigned kind, unsigned slot, unsigned x,
    unsigned y, unsigned remaining)
{
	assert(kind >= 1u && kind <= 3u && slot < 10u && x < 1440u && y < 3200u && remaining < 32u);
	memset(event, 0, 8u);
	event[0] = (uint8_t)((kind << 4) | 3u);
	event[1] = (uint8_t)((slot << 4) | 1u);
	event[2] = (uint8_t)x;
	event[3] = (uint8_t)((x >> 8) | ((y & 15u) << 4));
	event[4] = (uint8_t)(y >> 4);
	event[7] = (uint8_t)remaining;
}

static void
prepare_event_model(bool permanent)
{
	reset_model(3u, true);
	vt.gcc = VT_GCC_PA; vt.tlmm = VT_TLMM_PA; vt.se = VT_SE_PA; vt.wrap = VT_WRAP_PA;
	vt.tx_depth = vt.rx_depth = 16u;
	vt.spi_ready = vt.id_valid = vt.sysinfo_valid = vt.reference_fw = true;
	vt.seconds = permanent ? 0u : 30u;
	custom_scan = true;
	scan_queued = 8u; /* A legal empty batch unless this test supplies contacts. */
}

static void
queue_scan_again(void)
{
	assert(queue_position == queued);
	queued = scan_queued;
	queue_position = 0;
	memcpy(event_queue, scan_events, queued);
}

static unsigned close_after_sleeps;

static void
close_on_sleep(void)
{
	if (event_sleeps >= close_after_sleeps) { hid_closed = true; }
}

static void
jump_past_deadline(void)
{
	assert(event_sleeps == 1u);
	now_ns = scan_started_at + ((uint64_t)vt.seconds + 1u) * 1000000000ull;
}

static void
jump_long_session(void)
{
	static const uint64_t seconds[] = {601u, 3601u, 86401u};
	assert(event_sleeps >= 1u && event_sleeps <= 4u);
	if (event_sleeps == 4u) {
		hid_closed = true;
		return;
	}
	unsigned next = event_sleeps;
	now_ns = scan_started_at + seconds[next - 1u] * 1000000000ull;
	assert(queue_position == queued);
	make_touch(event_queue, 3u, next - 1u, 100u + next, 200u, 1u);
	make_touch(event_queue + 8u, 1u, next, 200u + next, 300u, 0u);
	queued = 16u; queue_position = 0;
}

static void
repeat_stats_then_close(void)
{
	assert(event_sleeps >= 1u && event_sleeps <= 3u);
	if (event_sleeps == 3u) { hid_closed = true; } else { queue_scan_again(); }
}

static unsigned fault_offset, force_before_fault, commands_before_fault;

static void
inject_next_batch_fault(void)
{
	assert(event_sleeps == 1u && vt.parser.active_mask == 1u && vt.parser.skip_extension == 1u);
	assert(queue_position == queued);
	make_touch(event_queue, 2u, 0u, 101u, 201u, 1u);
	make_touch(event_queue + 8u, 1u, 1u, 300u, 400u, 0u);
	queued = 16u; queue_position = 0;
	fail_command = commands + fault_offset;
	commands_before_fault = commands;
	force_before_fault = force_defaults;
}

static void
assert_released(void)
{
	assert(vt.parser.active_mask == 0 && vt.parser.skip_extension == 0 &&
	    vt.emitted_mask == 0 && hid_retained_mask == 0);
}

static void
test_permanent_sessions(void)
{
	reset_model(1u, false); boot_venus = boot_enabled = 1; boot_stage = 3;
	venus_touch_init();
	assert(thread_starts == 1 && vt.seconds == 600u && !vt_permanent());
	passed("stage3 still defaults to a 600-second diagnostic session");
	reset_model(1u, false); boot_venus = boot_enabled = 1; boot_stage = 3;
	boot_seconds_present = true; boot_seconds = 0;
	venus_touch_init(); venus_touch_init();
	assert(thread_starts == 1 && vt_permanent() && vt.seconds == 0u && writes == 0);
	passed("only explicit stage3 seconds=0 schedules one permanent worker");
	static const int bad_session_args[][3] = {
		{0,0,8}, {1,0,8}, {2,0,8}, {4,0,8}, {3,-1,8},
		{3,1,8}, {3,29,8}, {3,3601,8}, {3,0,0}, {3,0,3}, {3,0,101}
	};
	for (unsigned i = 0; i < sizeof(bad_session_args) / sizeof(bad_session_args[0]); ++i) {
		reset_model(1u, false); boot_venus = boot_enabled = 1;
		boot_stage_present = boot_seconds_present = boot_poll_present = true;
		boot_stage = bad_session_args[i][0]; boot_seconds = bad_session_args[i][1]; boot_poll = bad_session_args[i][2];
		venus_touch_init();
		assert(thread_starts == 0 && writes == 0);
	}
	passed("permanent option rejects invalid stage seconds and poll values before any writes");
	for (unsigned seconds = 30u; seconds <= 3600u; seconds += 3570u) {
		reset_model(1u, false); boot_venus = boot_enabled = 1; boot_stage = 3;
		boot_seconds_present = true; boot_seconds = (int)seconds;
		venus_touch_init(); assert(thread_starts == 1 && !vt_permanent() && vt.seconds == seconds);
	}
	passed("finite diagnostic session bounds 30 and 3600 remain accepted");

	prepare_event_model(true);
	make_touch(scan_events, 1u, 0u, 100u, 200u, 0u);
	event_sleep_hook = jump_long_session;
	vt_event_loop();
	assert(scans == 1 && vt.stop_reason == VT_STOP_HID_CLOSED && !vt.faulted);
	assert(vt.callback_down == 4u && hid_count == 8u && event_sleeps == 4u);
	assert(hid_events[2].down == 1 && hid_events[2].slot == 1 && hid_events[2].at - scan_started_at >= 601000000000ull);
	assert(hid_events[4].down == 1 && hid_events[4].slot == 2 && hid_events[4].at - scan_started_at >= 3601000000000ull);
	assert(hid_events[6].down == 1 && hid_events[6].slot == 3 && hid_events[6].at - scan_started_at >= 86401000000000ull);
	assert_released();
	passed("permanent session delivers new contacts after 600s 3600s and virtual24h then releases on close");

	prepare_event_model(false); vt.seconds = 600u;
	make_touch(scan_events, 1u, 0u, 100u, 200u, 0u);
	event_sleep_hook = jump_past_deadline;
	vt_event_loop();
	assert(vt.stop_reason == VT_STOP_SESSION_DEADLINE && event_sleeps == 1u);
	assert(hid_count == 2 && hid_events[1].down == 0 && vt.callback_up == 1u && !vt.delivery_lost);
	assert_released();
	passed("finite deadline releases a held contact and reports session-deadline");
	prepare_event_model(false); freeze_event_time = true;
	vt_event_loop();
	assert(vt.stop_reason == VT_STOP_SESSION_ITERATIONS && event_sleeps == 300u && event_fifo_reads == 300u);
	assert(now_ns < 1000000ull && !vt.faulted);
	passed("diagnostic iteration budget remains finite even if the event clock stops advancing");

	static const uint8_t id_command[] = {0xfb, 0x20, 0x00, 0x00, 0x00};
	uint8_t id[2];
	prepare_event_model(true); vt.transfers = VT_MAX_TRANSFERS - 1u;
	assert(vt_st_read(id_command, sizeof(id_command), id, sizeof(id)) && id[0] == 0x36u);
	assert(vt_st_read(id_command, sizeof(id_command), id, sizeof(id)) && id[1] == 0x40u);
	assert(vt.transfers == VT_MAX_TRANSFERS + 3ull && commands == 4u && !vt.fragment_held && !vt.faulted);
	passed("permanent ST messages cross the old three-million operation ceiling and continue");
	prepare_event_model(false); vt.transfers = VT_MAX_TRANSFERS - 1u;
	assert(!vt_st_read(id_command, sizeof(id_command), id, sizeof(id)));
	assert(vt.stop_reason == VT_STOP_TRANSFER_LIMIT && commands == 0u && writes == 0u && !vt.fragment_held);
	assert(vt.transfers == VT_MAX_TRANSFERS - 1u && aborts == 0u);
	passed("diagnostic message reserves both phases before CS and rejects a one-operation remainder");
	prepare_event_model(false); vt.transfers = VT_MAX_TRANSFERS - 2u;
	assert(vt_st_read(id_command, sizeof(id_command), id, sizeof(id)));
	assert(vt.transfers == VT_MAX_TRANSFERS && !vt.fragment_held);
	assert(!vt_st_read(id_command, sizeof(id_command), id, sizeof(id)) && commands == 2u && !vt.faulted);
	passed("diagnostic exact two-operation remainder completes one message and then stops");
	prepare_event_model(false); vt.transfers = VT_MAX_TRANSFERS - 6u;
	make_touch(scan_events, 1u, 0u, 100u, 200u, 0u);
	vt_event_loop();
	assert(vt.stop_reason == VT_STOP_TRANSFER_LIMIT && commands == 5u && hid_count == 2u && !vt.faulted);
	assert(vt.transfers == VT_MAX_TRANSFERS - 1u && !vt.fragment_held && aborts == 0u);
	assert_released();
	passed("diagnostic transfer exhaustion releases active contacts without starting a partial message");

	static const uint64_t seeds[] = {UINT32_MAX - 1ull, UINT64_MAX - 1u, UINT64_MAX};
	for (unsigned s = 0; s < sizeof(seeds) / sizeof(seeds[0]); ++s) {
		prepare_event_model(true);
		uint64_t seed = seeds[s];
		vt.transfers = vt.batches = vt.callback_down = vt.callback_move = vt.callback_up = vt.callback_dropped = seed;
		vt.records = s == 1u ? UINT64_MAX - 16u : seed;
		for (unsigned i = 0; i < 8u; ++i) {
			make_touch(scan_events + i * 32u, 1u, 0u, 100u, 200u, 31u - i * 4u);
			make_touch(scan_events + i * 32u + 8u, 2u, 0u, 101u, 201u, 30u - i * 4u);
			make_touch(scan_events + i * 32u + 16u, 3u, 0u, 101u, 201u, 29u - i * 4u);
			scan_events[i * 32u + 24u] = 0x43u; /* Legal status: consumes the fourth record. */
			scan_events[i * 32u + 31u] = (uint8_t)(28u - i * 4u);
		}
		scan_queued = sizeof(scan_events); event_sleep_hook = repeat_stats_then_close;
		vt_event_loop();
		assert(vt.stop_reason == VT_STOP_HID_CLOSED && event_sleeps == 3u && hid_count == 72u);
		assert(!vt.delivery_lost && vt.callback_dropped == seed); /* Statistics cannot stop delivery. */
		if (s == 0u) {
			assert(vt.transfers == seed + 15u && vt.batches == seed + 3u && vt.records == seed + 96u);
			assert(vt.callback_down == seed + 24u && vt.callback_move == seed + 24u && vt.callback_up == seed + 24u);
		} else {
			assert(vt.transfers == UINT64_MAX && vt.batches == UINT64_MAX && vt.records == UINT64_MAX);
			assert(vt.callback_down == UINT64_MAX && vt.callback_move == UINT64_MAX && vt.callback_up == UINT64_MAX);
		}
		vt_emit(NULL, 0u, 1, 100u, 200u); vt_emit(NULL, 1u, 1, 100u, 200u);
		assert(vt.delivery_lost && vt.callback_dropped == (s == 0u ? seed + 2u : UINT64_MAX));
		assert(hid_count == 72u); assert_released();
	}
	passed("all seven counters cross32bits or saturate64bits while 32-record batches and delivery stay live");

	static const unsigned polls[] = {4u, 5u, 6u, 7u, 8u, 11u, 16u, 100u};
	for (unsigned p = 0; p < sizeof(polls) / sizeof(polls[0]); ++p) {
		prepare_event_model(true); vt.poll_ms = polls[p];
		close_after_sleeps = 30u; event_sleep_hook = close_on_sleep;
		vt_event_loop();
		unsigned period = (32u + polls[p] - 1u) / polls[p];
		assert(event_sleeps == 30u && event_fifo_reads == (29u / period) + 1u);
		for (unsigned i = 0; i < event_fifo_reads; ++i) { assert(fifo_loop_indices[i] == i * period); }
		assert(vt.stop_reason == VT_STOP_HID_CLOSED && !vt.faulted);
	}
	passed("bounded phase preserves fallback cadence for all eight periods including3 5 6 and7");
	prepare_event_model(true); vt.poll_ms = 5u; tlmm_regs[VT_PIN_IO(23) / 4u] = 0;
	close_after_sleeps = 30u; event_sleep_hook = close_on_sleep; vt_event_loop();
	assert(event_fifo_reads == 30u && event_sleeps == 30u);
	passed("active-low IRQ still polls every configured interval between fallback phases");

	prepare_event_model(true);
	for (unsigned i = 0; i < 10u; ++i) { make_touch(scan_events + i * 8u, 1u, i, 100u + i, 200u, 9u - i); }
	scan_queued = 80u; close_after_sleeps = 1u; event_sleep_hook = close_on_sleep;
	vt_event_loop();
	assert(vt.stop_reason == VT_STOP_HID_CLOSED && vt.delivery_lost && hid_count == 20u && vt.callback_dropped == 10u);
	assert_released();
	unsigned stopped_commands = commands;
	hid_closed = false; vt.started = true; venus_touch_init();
	assert(commands == stopped_commands && thread_starts == 0 && scans == 1u);
	passed("HID close releases ten tracked slots and reopening does not start another worker");
	prepare_event_model(true);
	for (unsigned i = 0; i < 3u; ++i) { make_touch(scan_events + i * 8u, 1u, i, 100u + i, 200u, 2u - i); }
	scan_queued = 24u; close_at_ready_check = 4u;
	vt_event_loop();
	assert(vt.stop_reason == VT_STOP_DELIVERY_LOST && vt.delivery_lost && hid_count == 4u && event_sleeps == 0u);
	assert(hid_events[0].down == 1 && hid_events[0].slot == 0);
	for (unsigned i = 1; i < hid_count; ++i) { assert(hid_events[i].down == 0); }
	assert(vt.callback_dropped == 5u && scans == 1u);
	assert_released();
	passed("consumer loss between loop readiness and emission latches delivery loss and suppresses later downs");
	prepare_event_model(true); hid_ready_at = UINT64_MAX;
	vt_event_loop();
	assert(vt.stop_reason == VT_STOP_HID_TIMEOUT && scans == 0u && commands == 0u && now_ns == 120000000000ull);
	passed("permanent mode still bounds initial HID readiness at120seconds without scanning");

	prepare_event_model(true);
	for (unsigned i = 0; i < 5u; ++i) { scan_events[i * 8u] = i % 2u ? 0u : 0x10u; }
	scan_queued = 40u; close_after_sleeps = 5u; event_sleep_hook = close_on_sleep; vt_event_loop();
	assert(vt.stop_reason == VT_STOP_HID_CLOSED && vt.batches == 5u && event_sleeps == 5u && !vt.faulted);
	passed("bad good-empty bad good-empty bad does not accumulate a lifetime malformed stop");
	prepare_event_model(true);
	make_touch(scan_events, 1u, 0u, 100u, 200u, 0u);
	scan_events[8] = 0x10u;
	make_touch(scan_events + 16u, 1u, 1u, 100u, 200u, 0u);
	scan_events[24] = 0x10u;
	scan_events[40] = 0x10u;
	make_touch(scan_events + 48u, 1u, 2u, 100u, 200u, 0u);
	scan_queued = 56u; close_after_sleeps = 7u; event_sleep_hook = close_on_sleep; vt_event_loop();
	assert(vt.stop_reason == VT_STOP_HID_CLOSED && vt.batches == 7u && hid_count == 6u);
	assert_released();
	passed("isolated malformed batches release old contacts and legal batches permit later contacts");
	prepare_event_model(true);
	make_touch(scan_events, 1u, 0u, 100u, 200u, 0u);
	for (unsigned i = 1u; i <= 3u; ++i) { scan_events[i * 8u] = 0x10u; }
	make_touch(scan_events + 32u, 1u, 1u, 100u, 200u, 0u);
	scan_queued = 40u; vt_event_loop();
	assert(vt.stop_reason == VT_STOP_MALFORMED && vt.batches == 4u && queue_position == 32u && hid_count == 2u);
	assert_released();
	unsigned released_count = hid_count;
	assert(venus_fts_release_all(&vt.parser) == 0u && venus_fts_release_all(&vt.parser) == 0u && hid_count == released_count);
	passed("third consecutive malformed batch stops before trailing contacts and repeated cleanup is idempotent");

	static const struct { enum model_command_fault fault; unsigned offset; const char *name; } failures[] = {
		{MODEL_STALL_TX, 1u, "first-record TX timeout"},
		{MODEL_RX_COUNT, 2u, "first-record invalid RX FIFO count"},
		{MODEL_PARTIAL_RX, 2u, "first-record partial RX error"},
		{MODEL_STALL_TX, 3u, "tail TX timeout"},
		{MODEL_RX_COUNT, 4u, "tail invalid RX FIFO count"},
		{MODEL_PARTIAL_RX, 4u, "tail partial RX error"},
		{MODEL_BUSY_AFTER_TX, 1u, "foreign owner between first TX and RX"},
		{MODEL_BUSY_AFTER_TX, 3u, "foreign owner between tail TX and RX"}
	};
	for (unsigned f = 0; f < sizeof(failures) / sizeof(failures[0]); ++f) {
		prepare_event_model(true);
		make_touch(scan_events, 1u, 0u, 100u, 200u, 1u);
		scan_events[8] = 0x53u; scan_events[9] = 0x02u; scan_events[10] = 0x18u;
		scan_queued = 16u; command_fault = failures[f].fault; fault_offset = failures[f].offset;
		event_sleep_hook = inject_next_batch_fault;
		vt_worker(NULL, 0);
		assert(vt.stop_reason == VT_STOP_TRANSPORT && vt.faulted && terminated == 1u);
		assert(commands == commands_before_fault + fault_offset && event_sleeps == 1u);
		assert(hid_count == 2u && hid_events[0].down == 1 && hid_events[1].down == 0);
		assert(vt.batches == 1u && scans == 1u && resets == 0u && power_calls == 0u && avdd_writes == 0u);
		if (command_fault == MODEL_BUSY_AFTER_TX) {
			assert(aborts == 0u && force_defaults == force_before_fault && vt.fragment_held);
		} else {
			assert(aborts == 1u && force_defaults == force_before_fault + 1u && !vt.fragment_held);
		}
		if (command_fault == MODEL_PARTIAL_RX) { assert(reply_position == 4u); }
		assert_released(); passed(failures[f].name);
	}
	for (unsigned reset_event = 0; reset_event < 2u; ++reset_event) {
		prepare_event_model(true);
		make_touch(scan_events, 1u, 0u, 100u, 200u, 2u);
		scan_events[8] = reset_event ? 0x03u : 0xf3u; scan_events[15] = 1u;
		make_touch(scan_events + 16u, 1u, 1u, 100u, 200u, 0u);
		scan_queued = 24u; vt_event_loop();
		assert(vt.stop_reason == (reset_event ? VT_STOP_CONTROLLER_RESET : VT_STOP_CONTROLLER_ERROR));
		assert(vt.batches == 1u && vt.records == 2u && hid_count == 2u && event_sleeps == 0u);
		assert(scans == 1u && resets == 0u && power_calls == 0u); assert_released();
	}
	passed("controller reset and error each release once discard trailing contacts and never reinitialize");
}

int main(void)
{
	reset_model(1, false); vt_worker(NULL, 0);
	assert(writes == 0 && se_reads == 0 && terminated == 1); passed("stage1 clocks off: zero writes and no SE/WRAP access");
	reset_model(1, true); vt_worker(NULL, 0);
	assert(writes == 0 && se_reads > 0 && vt.transfers == 0); passed("stage1 readable clocks: snapshots without side effects");
	reset_model(2, false); vt_worker(NULL, 0);
	assert(vt.transfers == 6 && vt.id_valid && vt.sysinfo_valid && vt.reference_fw);
	assert(scans == 0 && resets == 0 && aborts == 0 && (gcc_regs[VT_GCC_VOTE / 4u] & (1u << 5)));
	assert(se_regs[VT_M_CLK_CFG / 4u] == 0x41 && vt.sysinfo[16] == 0x84);
	passed("stage2 exact FB/A7 phases and 209-byte RX across 16-word FIFO");
	reset_model(2, false); model_id[0] = 0x12; model_id[1] = 0x34; vt_worker(NULL, 0);
	assert(vt.id_valid && vt.sysinfo_valid && vt.transfers == 6 && scans == 0); passed("no compiled chip-ID whitelist");
	reset_model(2, true); se_regs[VT_FIFO_DISABLE / 4u] = 1; vt_worker(NULL, 0);
	assert(writes == 0 && vt.transfers == 0); passed("FIFO-disabled mode is refused despite nonzero FIFO depths");
	reset_model(2, true); se_regs[VT_FW_REV / 4u] = 0x201; vt_worker(NULL, 0);
	assert(writes == 0 && vt.transfers == 0); passed("non-SPI loaded protocol is not reprogrammed");
	reset_model(2, true); se_regs[VT_STATUS / 4u] = 1; vt_worker(NULL, 0);
	assert(writes == 0 && aborts == 0 && vt.transfers == 0); passed("busy pre-existing sequencer is not aborted or reconfigured");
	reset_model(2, false); gcc_regs[VT_RCG_DFS / 4u] = 1;
	for (unsigned i = 0; i < 8; ++i) { gcc_regs[VT_RCG_LEVEL(i) / 4u] = 0x601; }
	vt_worker(NULL, 0); assert(se_reads == 0 && se_writes == 0 && vt.transfers == 0); passed("DFS without existing XO level stops before SE access");
	reset_model(2, false); gcc_regs[VT_RCG_DFS / 4u] = 1;
	for (unsigned i = 0; i < 8; ++i) { gcc_regs[VT_RCG_LEVEL(i) / 4u] = 0x601; }
	gcc_regs[VT_RCG_LEVEL(3) / 4u] = 1; vt_worker(NULL, 0);
	assert(vt.clk_sel == 3 && se_regs[VT_CLK_SEL / 4u] == 3 && vt.transfers == 6); passed("DFS selects observed XO level without table writes");
	reset_model(2, false); rcg_stall = true; vt_worker(NULL, 0);
	assert(se_reads == 0 && se_writes == 0 && now_ns < 21000000000ull); passed("RCG timeout has finite deadline and no SE access");
	reset_model(2, false); stall_tx = true; vt_worker(NULL, 0);
	assert(aborts == 1 && vt.faulted && vt.transfers == 1 && now_ns < 21000000000ull); passed("stalled transfer aborts once and exits");
	reset_model(2, false); corrupt_rx_count = true; vt_worker(NULL, 0);
	assert(aborts == 1 && vt.faulted && vt.transfers == 2); passed("invalid RX word count cannot overrun the FIFO loop");
	reset_model(2, false); corrupt_rx_last = true; vt_worker(NULL, 0);
	assert(aborts == 1 && vt.faulted && vt.transfers == 2); passed("partial RX overlength rejected before out-of-bounds copy");
	reset_model(2, false); tlmm_regs[VT_PIN_IO(132) / 4u] = 0; vt_worker(NULL, 0);
	assert(writes == 0 && vt.transfers == 0 && resets == 0 && scans == 0 && tlmm_regs[VT_PIN_IO(132) / 4u] == 0); passed("known AVDD-off condition stops before any hardware write");
	reset_model(3, false); vt.reset = 1; hid_ready_at = 30000000000ull; vt_worker(NULL, 0);
	assert(scans == 1 && resets == 1 && avdd_writes == 0 && hid_count == 3 && !vt.parser.active_mask);
	assert(hid_events[0].down == 1 && hid_events[0].x == 100 && hid_events[0].y == 200);
	assert(hid_events[1].down == 1 && hid_events[1].x == 110 && hid_events[1].y == 210 && hid_events[2].down == 0);
	assert(now_ns >= 60000000000ull && now_ns < 61000000000ull); passed("stage3 explicit reset, late HID, advertised FIFO tail and bounded session");
	reset_model(3, false); scan_error = true; vt_worker(NULL, 0);
	assert(hid_count == 2 && hid_events[0].down == 1 && hid_events[1].down == 0 && vt.batches == 1 && !vt.parser.active_mask);
	passed("controller error releases active contact and ends worker");
	reset_model(3, false); hid_ready_at = UINT64_MAX; vt_worker(NULL, 0);
	assert(scans == 0 && now_ns >= 140000000000ull && now_ns < 141000000000ull); passed("HID readiness waits at most120s without a scan command");
	reset_model(1, false); venus_touch_init(); assert(thread_starts == 0 && writes == 0);
	reset_model(1, false); boot_venus = boot_enabled = 1; venus_touch_init(); venus_touch_init();
	assert(thread_starts == 1 && vt.stage == 1 && vt.start_delay == 20); passed("default disabled, opt-in stage1, and single worker");

	prepare_avdd_handoff(); vt_worker(NULL, 0);
	assert(avdd_writes == 2 && resets == 1 && scans == 1 && hid_count == 3);
	assert(fb_reads == 2 && sysinfo_reads == 1 && !vt.ready_timeout);
	assert(tlmm_regs[VT_PIN_CFG(132) / 4u] == 0x201u);
	assert(venus_test_mmio_read(VT_TLMM_PA, VT_PIN_IO(132)) == 3u);
	assert(tlmm_regs[VT_PIN_CFG(22) / 4u] == 0x2c0u && !vt.reset_held);
	passed("run144 input-low handoff: reset held, AVDD OUT before OE, settle15ms before SPI mux and release");
	prepare_avdd_handoff();
	tlmm_regs[VT_PIN_CFG(132) / 4u] = (1u << 17) | (1u << 11) | (4u << 6) | (5u << 2) | 3u;
	vt_worker(NULL, 0);
	assert(tlmm_regs[VT_PIN_CFG(132) / 4u] == ((1u << 17) | (1u << 11) | (1u << 12) | (4u << 6) | VT_PIN_OE | 3u));
	assert(scans == 1 && avdd_writes == 2); passed("GPIO132 preserves drive pull reserved fields and enables advertised eGPIO");
	prepare_avdd_handoff(); avdd_cfg_ignored = true; vt_worker(NULL, 0);
	assert(avdd_writes == 2 && resets == 0 && vt.transfers == 0 && scans == 0 && vt.reset_held);
	assert(tlmm_regs[VT_PIN_CFG(48) / 4u] == 0); passed("ignored AVDD config write stops before SPI pin mux and commands");
	prepare_avdd_handoff(); avdd_out_ignored = true; vt_worker(NULL, 0);
	assert(avdd_writes == 2 && resets == 0 && vt.transfers == 0 && scans == 0); passed("ignored AVDD latch write cannot pass the pad check");
	prepare_avdd_handoff(); avdd_pad_stuck_low = true; vt_worker(NULL, 0);
	assert(tlmm_regs[VT_PIN_IO(132) / 4u] & VT_PIN_OUT);
	assert(avdd_writes == 2 && resets == 0 && vt.transfers == 0 && scans == 0); passed("AVDD latch high with pad low stops after bounded settle");
	for (unsigned fail_io = 0; fail_io < 2u; ++fail_io) {
		prepare_avdd_handoff();
		tlmm_regs[(fail_io ? VT_PIN_IO(132) : VT_PIN_CFG(132)) / 4u] = 0xffffffffu;
		vt_worker(NULL, 0);
		assert(avdd_writes == 0 && !reset_low_seen && resets == 0 && vt.transfers == 0);
	}
	passed("unreadable AVDD cfg or IO stops before all GPIO writes");
	prepare_avdd_handoff(); reset_pad_stuck_high = true; vt_worker(NULL, 0);
	assert(avdd_writes == 0 && resets == 0 && vt.transfers == 0 && scans == 0); passed("reset pad stuck high blocks AVDD enable");
	prepare_avdd_handoff(); reset_pad_stuck_low = true; vt_worker(NULL, 0);
	assert(avdd_writes == 2 && resets == 1 && vt.transfers == 0 && !vt.ready_timeout && fb_reads == 0);
	passed("reset high latch with low pad stops before controller reads");
	for (unsigned failure = 0; failure < 4u; ++failure) {
		prepare_avdd_handoff();
		reset_cfg_unreadable_at_release = failure == 0u;
		reset_io_unreadable_at_release = failure == 1u;
		reset_config_changed_at_release = failure == 2u;
		reset_raised_at_release = failure == 3u;
		vt_worker(NULL, 0);
		assert(avdd_writes == 2 && resets == 0 && vt.transfers == 0 && fb_reads == 0 && scans == 0);
	}
	passed("reset release refuses unreadable cfg IO changed configuration or lost low hold");
	prepare_avdd_handoff(); suppress_ready = true; vt_worker(NULL, 0);
	assert(vt.ready_timeout && vt.id_valid && fifo_reads == 100 && fb_reads == 2 && sysinfo_reads == 0);
	assert(vt.transfers == 204 && scans == 0 && now_ns < 22000000000ull);
	passed("ready timeout logs two valid FB replies but never reads sysinfo or scans");
	prepare_avdd_handoff(); suppress_ready = true; model_id[0] = model_id[1] = 0; vt_worker(NULL, 0);
	assert(vt.ready_timeout && !vt.id_valid && fifo_reads == 100 && fb_reads == 2 && sysinfo_reads == 0);
	assert(vt.transfers == 204 && scans == 0 && now_ns < 22000000000ull);
	passed("all-zero FB after ready timeout remains bounded diagnostic failure");
	prepare_avdd_handoff(); corrupt_rx_count = true; vt_worker(NULL, 0);
	assert(vt.faulted && aborts == 1 && !vt.ready_timeout && fb_reads == 0 && scans == 0 && vt.transfers == 2);
	passed("ready transfer error aborts once without follow-on ID probe");
	prepare_avdd_handoff(); model_id[0] = model_id[1] = 0; vt_worker(NULL, 0);
	assert(!vt.id_valid && vt.sysinfo_valid && scans == 0 && fb_reads == 2);
	passed("AVDD and ready cannot bypass nonempty chip-ID requirement");
	prepare_avdd_handoff(); invalid_sysinfo = true; vt_worker(NULL, 0);
	assert(vt.id_valid && !vt.sysinfo_valid && scans == 0 && sysinfo_reads == 1);
	passed("AVDD ready and chip-ID cannot bypass valid sysinfo requirement");
	static const int invalid_args[][3] = {{1,0,1}, {2,0,1}, {3,0,1}, {3,1,2}};
	for (unsigned i = 0; i < sizeof(invalid_args) / sizeof(invalid_args[0]); ++i) {
		reset_model(1, false); boot_venus = boot_enabled = 1;
		boot_stage = invalid_args[i][0]; boot_reset = invalid_args[i][1]; boot_avdd = invalid_args[i][2];
		venus_touch_init(); assert(thread_starts == 0 && writes == 0);
	}
	passed("AVDD rejects stage1 stage2 reset-not-selected and nonboolean opt-ins");
	reset_model(1, false); boot_venus = boot_enabled = boot_reset = boot_avdd = 1; boot_stage = 3;
	venus_touch_init(); assert(thread_starts == 1 && vt.avdd == 1 && vt.reset == 1 && vt.stage == 3 && writes == 0);
	passed("explicit stage3 reset and AVDD args schedule exactly one worker without immediate writes");
	prepare_avdd_handoff(); vt.vdd = 1u; vt_worker(NULL, 0);
	assert(power_calls == 1 && power_votes == 0 && writes == 0 && vt.transfers == 0 && !reset_low_seen);
	passed("VDD diagnosis performs no GPIO clock or SPI writes");
	prepare_avdd_handoff(); vt.vdd = 2u; power_error = 5; vt_worker(NULL, 0);
	assert(power_calls == 1 && power_votes == 1 && vt.reset_held && !avdd_enable_seen && vt.transfers == 0 && scans == 0);
	passed("failed VDD vote leaves reset held low and never enables AVDD or scans");
	prepare_avdd_handoff(); vt.vdd = 2u; vt_worker(NULL, 0);
	assert(power_calls == 1 && power_votes == 1 && avdd_enable_seen && resets == 1 && scans == 1);
	passed("successful VDD preparation precedes AVDD reset release and scanning");
	static const int bad_vdd[][4] = {{1,1,1,2}, {2,1,1,2}, {3,0,1,2}, {3,1,0,2}, {3,1,1,3}};
	for (unsigned i = 0; i < sizeof(bad_vdd) / sizeof(bad_vdd[0]); ++i) {
		reset_model(1, false); boot_venus = boot_enabled = 1;
		boot_stage = bad_vdd[i][0]; boot_reset = bad_vdd[i][1];
		boot_avdd = bad_vdd[i][2]; boot_vdd = bad_vdd[i][3];
		venus_touch_init(); assert(thread_starts == 0 && writes == 0 && power_calls == 0);
	}
	passed("VDD boot option rejects wrong stage reset AVDD and value");
	test_permanent_sessions();
	fprintf(stderr, "%u transport contract tests passed\n", tests);
	return 0;
}
