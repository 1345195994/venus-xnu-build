/*
 * Host contracts for the actual RPMh source, compiled in this translation unit.
 * Register locations and the fake cmd-db are specified independently below.
 * The peripheral model accepts writes, launches one command on a rising trigger,
 * completes it after bounded reads, and implements source-gated W1C IRQ
 * semantics: a completed command need not latch an IRQ when its inherited
 * source enable is clear. GICD and the entire RSC IRQ_ENABLE word are read-only
 * to this client. Failure
 * cases change hardware observations; they do not reimplement driver decisions.
 * No mapped address is dereferenced and no device/network/CI I/O is performed.
 */
#define VENUS_RPMH_HOST_TEST 1
#include <stdarg.h>
#include <stdlib.h>
#include <limits.h>
#include "sweet_rpmh.c"
#undef printf

enum {
    M_RSC_PA = 0x18220000u, M_TCS_PA = 0x18220d00u,
    M_DB_PA = 0x80860000u, M_GICD_PA = 0x17a00000u, M_RSC_BYTES = 0x100u,
    M_TCS_BYTES = 0x3000u, M_DB_BYTES = 0x20000u, M_GICD_BYTES = 0x1000u,
    M_STRIDE = 0x2a0u, M_CMD_STRIDE = 0x14u,
    M_IRQ_EN = 0x00u, M_IRQ_STATUS = 0x04u, M_IRQ_CLEAR = 0x08u,
    M_WAIT = 0x10u, M_CONTROL = 0x14u, M_IDLE = 0x18u, M_ENABLE = 0x1cu,
    M_MSG = 0x30u, M_ADDR = 0x34u, M_DATA = 0x38u,
    M_CMD_STATUS = 0x3cu, M_RESP = 0x40u,
    M_AMC = 0x10000u, M_TRIGGER = 0x1000000u, M_ACK = 0x10108u,
    M_ISSUED = 0x100u, M_COMPLETE = 0x10000u,
    M_G_CTLR = 0x000u, M_G_TYPER = 0x004u, M_G_IIDR = 0x008u,
    M_G_GROUP = 0x084u, M_G_ENABLE = 0x104u, M_G_PENDING = 0x204u,
    M_G_ACTIVE = 0x304u, M_G_GROUPMOD = 0xd04u, M_G_SPI37 = 1u << 5,
    M_DB_HEADER = 144u, M_ENTRY0 = 0x100u, M_ENTRY1 = 0x200u,
    M_AUX0 = 0x1000u, M_AUX1 = 0x1100u,
    M_NO_OFFSET = UINT_MAX
};

enum completion {
    C_OK, C_NO_FRESH_IRQ, C_ONLY_OTHER_IRQ, C_NO_COMPLETE, C_NO_ISSUED,
    C_BUSY, C_TIMEOUT, C_IRQ_ONES, C_IDLE_ONES, C_STATUS_ONES
};

enum fault_point {
    F_NONE, F_AFTER_SNAPSHOT, F_BEFORE_TRIGGER, F_POLL,
    F_COMPLETION, F_AFTER_ACK, F_FINAL_RESTORE
};
enum fault_target {
    F_SOURCE_OFF, F_OTHER_SOURCE_DRIFT, F_SOURCE_ONES, F_GIC_ENABLE,
    F_GIC_ACTIVE, F_GIC_RWP, F_GIC_TYPER_ZERO, F_GIC_CTLR_ONES,
    F_GIC_TYPER_ONES, F_GIC_IIDR_ONES, F_GIC_ENABLE_ONES, F_GIC_ACTIVE_ONES
};

struct write_event { uint32_t offset, value, before; };
struct command_event { unsigned slot; uint32_t address, value, msg; };
static struct {
    uint32_t rsc[M_RSC_BYTES / 4u], tcs[M_TCS_BYTES / 4u];
    uint32_t initial_tcs[M_TCS_BYTES / 4u];
    uint32_t gic[M_GICD_BYTES / 4u], initial_gic[M_GICD_BYTES / 4u];
    uint8_t db[M_DB_BYTES];
    bool mapped[4], boot_present[6];
    unsigned boot[6], allowed_slot;
    uint32_t map_failure, target;
    unsigned maps, reads, writes, irq_enable_reads, irq_status_reads;
    unsigned gic_reads, gic_writes, source_enable_writes, guard_checks;
    unsigned source_suppressed_completions;
    unsigned delay_calls, triggers, acknowledgements, poll_reads;
    uint64_t now_ns, delay_us, clock_step_ns;
    bool freeze_clock, inflight, event_applied, valid_completion;
    enum completion plan[3];
    unsigned event_after_reads;
    bool change_snapshot, snapshot_changed;
    uint32_t snapshot_offset, snapshot_value;
    bool drift_irq_before_write, late_irq_before_trigger, busy_before_write;
    bool ignore_irq_clear, ignore_cleanup_enable, ignore_final_command_restore;
    enum fault_point fault_point;
    enum fault_target fault_target;
    unsigned fault_command, fault_poll, fault_applied_at_poll;
    bool fault_applied;
    uint32_t ignore_write_offset;
    struct write_event write_log[256];
    struct command_event command_log[4];
} m;
static unsigned test_count, check_count;
static const char *case_name;
static char case_storage[160], last_driver_log[1024];

static void
fail(const char *expression, int line)
{
    fprintf(stderr, "FAIL %s at line %d: %s\nLast driver log: %s\n",
        case_name ? case_name : "initialization", line, expression, last_driver_log);
    exit(1);
}
#define CHECK(expression) do { ++check_count; if (!(expression)) { fail(#expression, __LINE__); } } while (0)

int
venus_rpmh_test_log(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = vsnprintf(last_driver_log, sizeof(last_driver_log), format, args);
    va_end(args);
    if (getenv("VENUS_RPMH_TEST_VERBOSE")) { fputs(last_driver_log, stdout); }
    return result;
}

static uint32_t *
treg(unsigned slot, unsigned reg)
{
    CHECK(slot < 8u && reg < M_STRIDE && !(reg & 3u));
    return &m.tcs[(slot * M_STRIDE + reg) / 4u];
}

static void
put16(unsigned offset, unsigned value)
{
    CHECK(offset + 2u <= sizeof(m.db) && value <= 0xffffu);
    m.db[offset] = (uint8_t)value;
    m.db[offset + 1u] = (uint8_t)(value >> 8);
}

static void
put32(unsigned offset, uint32_t value)
{
    CHECK(offset + 4u <= sizeof(m.db));
    for (unsigned i = 0; i < 4u; ++i) { m.db[offset + i] = (uint8_t)(value >> (i * 8u)); }
}

static void
db_header(unsigned slot, unsigned slave, unsigned entry, unsigned count,
    unsigned aux, unsigned version)
{
    CHECK(slot < 8u && entry >= M_DB_HEADER && aux >= M_DB_HEADER);
    unsigned h = 8u + slot * 16u;
    put16(h, slave); put16(h + 2u, entry - M_DB_HEADER);
    put16(h + 4u, aux - M_DB_HEADER); put16(h + 6u, count);
    put16(h + 8u, version);
}

static void
db_entry(unsigned offset, const uint8_t name[8], uint32_t address,
    unsigned aux_offset, unsigned aux_length)
{
    CHECK(offset + 24u <= sizeof(m.db));
    memcpy(m.db + offset, name, 8u);
    put32(offset + 8u, 0x10203040u); put32(offset + 12u, 0x50607080u);
    put32(offset + 16u, address);
    put16(offset + 20u, aux_length); put16(offset + 22u, aux_offset);
}

static const uint8_t target_name[8] = {'l', 'd', 'o', 'c', '2', 0, 0, 0};
static const uint8_t aux_bytes[5] = {0xa7, 0x13, 0x00, 0xf2, 0x5b};

static void
geometry(unsigned major, unsigned slots, unsigned commands)
{
    m.rsc[0] = (major << 16) | 3u;
    m.rsc[3] = (slots << 12) | (commands << 27);
}

static void
begin(const char *name)
{
    case_name = name;
    memset(&m, 0, sizeof(m));
    memset(last_driver_log, 0, sizeof(last_driver_log));
    rh_rsc = rh_tcs = rh_db = 0;
    vr_gicd = 0;
    rh_db_size = rh_ncpt = rh_lock = 0;
    rh_poisoned = vr_attempted = false;
    m.target = 0x0004d230u; /* synthetic VRM address, not a hardware discovery */
    m.ignore_write_offset = M_NO_OFFSET;
    m.event_after_reads = 2u;
    m.fault_command = 1u;
    m.fault_poll = 2u;
    for (unsigned i = 0; i < 6u; ++i) { m.boot_present[i] = true; m.boot[i] = 1u; }
    m.boot[2] = 3u; m.boot[5] = 2u;
    geometry(2u, 8u, 4u);
    m.rsc[1] = 0x2u; /* raw offset 4 is not interpreted as solver ownership */
    put32(0u, 1u); put32(4u, 0x0c0330dbu);
    put32(136u, 0xabcdef01u); /* recorded checksum, no invented validation */
    db_header(0u, 4u, M_ENTRY0, 1u, M_AUX0, 0x100u);
    db_entry(M_ENTRY0, target_name, m.target, 3u, sizeof(aux_bytes));
    memcpy(m.db + M_AUX0 + 3u, aux_bytes, sizeof(aux_bytes));
    m.tcs[M_IRQ_EN / 4u] = 0xa5a500c3u;
    m.tcs[M_IRQ_STATUS / 4u] = 0x40000040u;
    m.gic[M_G_CTLR / 4u] = 0x12u;
    m.gic[M_G_TYPER / 4u] = 0x037a000fu;
    m.gic[M_G_IIDR / 4u] = 0x0200043bu;
    m.gic[M_G_ENABLE / 4u] = 0x80000001u; /* unrelated SPIs may be enabled */
    m.gic[M_G_ACTIVE / 4u] = 0x00000008u;
    m.gic[M_G_PENDING / 4u] = M_G_SPI37; /* pending is diagnostic, not enabled */
    /* Group and modifier are RAZ at NS EL1 in this valid baseline. */
    for (unsigned t = 0; t < 8u; ++t) {
        *treg(t, M_IDLE) = 1u;
        *treg(t, M_MSG) = 0x300u + t;
        *treg(t, M_ADDR) = 0x80001000u + t * 16u;
        *treg(t, M_DATA) = 0x55aa1000u + t;
        *treg(t, M_CMD_STATUS) = M_ISSUED | M_COMPLETE; /* stale success */
        *treg(t, M_RESP) = 0x0000a000u + t;
    }
}

static void
begin_indexed(const char *prefix, unsigned index)
{
    snprintf(case_storage, sizeof(case_storage), "%s [%u]", prefix, index);
    begin(case_storage);
}

static void
pass(void)
{
    CHECK(m.gic_writes == 0u && m.source_enable_writes == 0u);
    ++test_count;
    printf("PASS %s\n", case_name);
}

static void
initial_state(void)
{
    memcpy(m.initial_tcs, m.tcs, sizeof(m.tcs));
    memcpy(m.initial_gic, m.gic, sizeof(m.gic));
}

vm_offset_t
ml_io_map(vm_offset_t address, vm_size_t size)
{
    unsigned index;
    if (address == M_RSC_PA) { index = 0; CHECK(size == M_RSC_BYTES); }
    else if (address == M_TCS_PA) { index = 1; CHECK(size == M_TCS_BYTES); }
    else if (address == M_DB_PA) { index = 2; CHECK(size == M_DB_BYTES); }
    else { CHECK(address == M_GICD_PA && size == M_GICD_BYTES); index = 3; }
    ++m.maps;
    CHECK(m.maps <= 4u && !m.mapped[index]); /* public helper is single-attempt */
    if (address == m.map_failure) { return 0; }
    m.mapped[index] = true;
    return address;
}

int
PE_parse_boot_argn(const char *name, void *result, int size)
{
    static const char *const names[] = {
        "venus", "venustouch", "venustouchstage", "venustouchreset",
        "venustouchavdd", "venustouchvdd"
    };
    CHECK(size == (int)sizeof(unsigned));
    for (unsigned i = 0; i < 6u; ++i) {
        if (!strcmp(name, names[i])) {
            if (!m.boot_present[i]) { return 0; }
            memcpy(result, &m.boot[i], sizeof(unsigned));
            return 1;
        }
    }
    CHECK(false);
    return 0;
}

void
clock_interval_to_deadline(unsigned interval, unsigned scale, uint64_t *deadline)
{
    *deadline = m.now_ns + (uint64_t)interval * scale;
}

uint64_t
mach_absolute_time(void)
{
    m.now_ns += m.clock_step_ns;
    return m.now_ns;
}

void
delay(unsigned us)
{
    ++m.delay_calls;
    CHECK(m.delay_calls <= 200000u);
    m.delay_us += us;
    if (!m.freeze_clock) { m.now_ns += (uint64_t)us * 1000u; }
    if (us == 100u && !m.writes && m.change_snapshot && !m.snapshot_changed) {
        CHECK(m.snapshot_offset < M_TCS_BYTES && !(m.snapshot_offset & 3u));
        m.tcs[m.snapshot_offset / 4u] = m.snapshot_value;
        m.snapshot_changed = true;
    }
}

static enum completion
current_plan(void)
{
    CHECK(m.triggers > 0u && m.triggers <= 3u);
    return m.plan[m.triggers - 1u];
}

/* External hardware changes. These updates are not client writes and are
 * deliberately independent of the candidate's guard implementation. */
static void
apply_fault(void)
{
    CHECK(!m.fault_applied);
    m.fault_applied = true;
    m.fault_applied_at_poll = m.poll_reads;
    switch (m.fault_target) {
    case F_SOURCE_OFF: m.tcs[M_IRQ_EN / 4u] &= ~(1u << m.allowed_slot); break;
    case F_OTHER_SOURCE_DRIFT: m.tcs[M_IRQ_EN / 4u] ^= 1u << 10; break;
    case F_SOURCE_ONES: m.tcs[M_IRQ_EN / 4u] = UINT32_MAX; break;
    case F_GIC_ENABLE: m.gic[M_G_ENABLE / 4u] |= M_G_SPI37; break;
    case F_GIC_ACTIVE: m.gic[M_G_ACTIVE / 4u] |= M_G_SPI37; break;
    case F_GIC_RWP: m.gic[M_G_CTLR / 4u] |= 0x80000000u; break;
    case F_GIC_TYPER_ZERO: m.gic[M_G_TYPER / 4u] &= ~31u; break;
    case F_GIC_CTLR_ONES: m.gic[M_G_CTLR / 4u] = UINT32_MAX; break;
    case F_GIC_TYPER_ONES: m.gic[M_G_TYPER / 4u] = UINT32_MAX; break;
    case F_GIC_IIDR_ONES: m.gic[M_G_IIDR / 4u] = UINT32_MAX; break;
    case F_GIC_ENABLE_ONES: m.gic[M_G_ENABLE / 4u] = UINT32_MAX; break;
    case F_GIC_ACTIVE_ONES: m.gic[M_G_ACTIVE / 4u] = UINT32_MAX; break;
    }
}

static void
hardware_poll(void)
{
    ++m.poll_reads;
    if (!m.fault_applied && m.fault_point == F_POLL &&
        m.triggers == m.fault_command && m.poll_reads == m.fault_poll) {
        apply_fault();
    }
    if (m.event_applied || m.poll_reads < m.event_after_reads) { return; }
    enum completion plan = current_plan();
    uint32_t bit = 1u << m.allowed_slot;
    m.event_applied = true;
    if (plan == C_TIMEOUT) { return; }
    if (!m.fault_applied && m.fault_point == F_COMPLETION && m.triggers == m.fault_command) {
        apply_fault();
    }
    *treg(m.allowed_slot, M_IDLE) = plan == C_BUSY ? 0u : 1u;
    *treg(m.allowed_slot, M_CMD_STATUS) =
        plan == C_NO_COMPLETE ? M_ISSUED :
        plan == C_NO_ISSUED ? M_COMPLETE : M_ISSUED | M_COMPLETE;
    if (plan != C_NO_FRESH_IRQ && plan != C_ONLY_OTHER_IRQ) {
        if (m.tcs[M_IRQ_EN / 4u] & bit) {
            m.tcs[M_IRQ_STATUS / 4u] |= bit;
        } else {
            ++m.source_suppressed_completions;
        }
    }
    if (plan == C_ONLY_OTHER_IRQ) { m.tcs[M_IRQ_STATUS / 4u] |= 1u << 5; }
    m.valid_completion = plan == C_OK && (m.tcs[M_IRQ_STATUS / 4u] & bit);
}

static void
check_tcs_read(unsigned offset)
{
    CHECK(offset < M_TCS_BYTES && !(offset & 3u));
    if (offset == M_IRQ_EN || offset == M_IRQ_STATUS) { return; }
    unsigned t = offset / M_STRIDE, reg = offset % M_STRIDE;
    CHECK(t < 8u);
    if (reg == M_WAIT || reg == M_CONTROL || reg == M_IDLE || reg == M_ENABLE) { return; }
    CHECK(reg >= M_MSG);
    unsigned c = (reg - M_MSG) / M_CMD_STRIDE;
    unsigned part = (reg - M_MSG) % M_CMD_STRIDE;
    CHECK(c < ((m.rsc[3] >> 27) & 31u) && c < 16u && part <= 16u && !(part & 3u));
}

uint32_t
venus_rpmh_test_read(vm_offset_t base, uint32_t offset)
{
    ++m.reads;
    CHECK(m.reads <= 1000000u && !(offset & 3u));
    if (base == M_RSC_PA) {
        CHECK(m.mapped[0] && (offset == 0u || offset == 4u || offset == 12u));
        return m.rsc[offset / 4u];
    }
    if (base == M_DB_PA) {
        CHECK(m.mapped[2] && offset <= M_DB_BYTES - 4u);
        uint32_t value = 0;
        for (unsigned i = 0; i < 4u; ++i) { value |= (uint32_t)m.db[offset + i] << (8u * i); }
        return value;
    }
    if (base == M_GICD_PA) {
        CHECK(m.mapped[3] && offset < M_GICD_BYTES);
        CHECK(offset == M_G_CTLR || offset == M_G_TYPER || offset == M_G_IIDR ||
            offset == M_G_GROUP || offset == M_G_ENABLE || offset == M_G_PENDING ||
            offset == M_G_ACTIVE || offset == M_G_GROUPMOD);
        ++m.gic_reads;
        if (offset == M_G_CTLR) { ++m.guard_checks; }
        return m.gic[offset / 4u];
    }
    CHECK(base == M_TCS_PA && m.mapped[1]);
    check_tcs_read(offset);
    if (offset == M_IRQ_EN) {
        ++m.irq_enable_reads;
        if (!m.fault_applied && m.fault_point == F_AFTER_SNAPSHOT &&
            m.irq_enable_reads == 3u && !m.writes) {
            apply_fault();
        }
        if (m.drift_irq_before_write && m.irq_enable_reads == 3u && !m.writes) {
            m.tcs[M_IRQ_EN / 4u] ^= 1u << 10;
        }
        if (m.busy_before_write && m.irq_enable_reads == 3u && !m.writes) {
            *treg(m.allowed_slot, M_IDLE) = 0u;
        }
    }
    if (offset == M_IRQ_STATUS) {
        ++m.irq_status_reads;
        if (m.inflight) { hardware_poll(); }
    }
    if (m.inflight && m.event_applied) {
        enum completion plan = current_plan();
        if ((plan == C_IRQ_ONES && offset == M_IRQ_STATUS) ||
            (plan == C_IDLE_ONES && offset == m.allowed_slot * M_STRIDE + M_IDLE) ||
            (plan == C_STATUS_ONES && offset == m.allowed_slot * M_STRIDE + M_CMD_STATUS)) {
            return UINT32_MAX;
        }
    }
    return m.tcs[offset / 4u];
}

void
venus_rpmh_test_write(vm_offset_t base, uint32_t offset, uint32_t value)
{
    if (base == M_GICD_PA) { ++m.gic_writes; }
    if (base == M_TCS_PA && offset == M_IRQ_EN) { ++m.source_enable_writes; }
    CHECK(m.gic_writes == 0u && m.source_enable_writes == 0u);
    CHECK(base == M_TCS_PA && m.mapped[1] && offset < M_TCS_BYTES && !(offset & 3u));
    uint32_t bit = 1u << m.allowed_slot;
    uint32_t before = m.tcs[offset / 4u];
    CHECK(m.writes < sizeof(m.write_log) / sizeof(m.write_log[0]));
    m.write_log[m.writes++] = (struct write_event){offset, value, before};
    if (offset == M_IRQ_CLEAR) {
        CHECK(value == bit && m.inflight && m.valid_completion);
        if (m.ignore_irq_clear) { return; }
        m.tcs[M_IRQ_STATUS / 4u] &= ~value;
        ++m.acknowledgements;
        m.inflight = false;
        if (!m.fault_applied && m.fault_point == F_AFTER_ACK && m.acknowledgements == m.fault_command) {
            apply_fault();
        }
        return;
    }
    unsigned t = offset / M_STRIDE, reg = offset % M_STRIDE;
    CHECK(t == m.allowed_slot && t < 2u);
    CHECK(reg == M_CONTROL || reg == M_ENABLE || reg == M_MSG || reg == M_ADDR || reg == M_DATA);
    CHECK(*treg(t, M_WAIT) == 0u); /* single-command client must never program WAIT */
    if (reg == M_ENABLE) { CHECK(value == 0u || value == 1u); }
    if (reg == M_CONTROL) { CHECK((value & ~(M_AMC | M_TRIGGER)) == 0u); }
    if (m.inflight && reg == M_CONTROL && !(value & M_TRIGGER)) { CHECK(m.valid_completion); }
    if (offset == m.ignore_write_offset ||
        (m.ignore_cleanup_enable && m.inflight && reg == M_ENABLE && value == 0u) ||
        (m.ignore_final_command_restore && m.acknowledgements == 3u && reg == M_MSG)) { return; }
    m.tcs[offset / 4u] = value;
    if (m.late_irq_before_trigger && !m.inflight && reg == M_CONTROL &&
        value == M_AMC && *treg(t, M_ENABLE) == 1u) {
        m.tcs[M_IRQ_STATUS / 4u] |= bit;
    }
    if (!m.fault_applied && m.fault_point == F_BEFORE_TRIGGER && !m.inflight &&
        m.triggers + 1u == m.fault_command && reg == M_CONTROL &&
        value == M_AMC && *treg(t, M_ENABLE) == 1u) {
        apply_fault();
    }
    if (!m.fault_applied && m.fault_point == F_FINAL_RESTORE &&
        m.acknowledgements == 3u && reg == M_DATA) {
        apply_fault();
    }
    if (reg != M_CONTROL || !(value & M_TRIGGER)) { return; }
    CHECK(before == M_AMC && value == (M_AMC | M_TRIGGER));
    CHECK(!m.inflight && !(m.tcs[M_IRQ_STATUS / 4u] & bit));
    CHECK(m.tcs[M_IRQ_EN / 4u] & bit);
    CHECK(!(m.gic[M_G_ENABLE / 4u] & M_G_SPI37) && !(m.gic[M_G_ACTIVE / 4u] & M_G_SPI37));
    CHECK(!(m.gic[M_G_CTLR / 4u] & 0x80000000u));
    CHECK(*treg(t, M_ENABLE) == 1u && *treg(t, M_MSG) == M_ACK);
    CHECK(m.triggers < 3u && m.acknowledgements == m.triggers);
    m.command_log[m.triggers] = (struct command_event){t, *treg(t, M_ADDR), *treg(t, M_DATA), *treg(t, M_MSG)};
    ++m.triggers;
    m.inflight = true;
    m.event_applied = m.valid_completion = false;
    m.poll_reads = 0;
    *treg(t, M_IDLE) = 0u;
    if (current_plan() != C_NO_FRESH_IRQ) { *treg(t, M_CMD_STATUS) = 0u; }
}

static void
no_repeat(unsigned vote)
{
    unsigned reads = m.reads, writes = m.writes, maps = m.maps, triggers = m.triggers;
    CHECK(venus_rpmh_touch(vote) == EIO);
    CHECK(m.reads == reads && m.writes == writes && m.maps == maps && m.triggers == triggers);
    CHECK(rh_lock == 0u);
}

static void
rejected(int expected)
{
    CHECK(venus_rpmh_touch(1u) == expected);
    CHECK(m.writes == 0u && m.triggers == 0u && rh_lock == 0u);
    CHECK(!rh_poisoned && vr_attempted);
    no_repeat(1u);
    pass();
}

static void
success(void)
{
    static const unsigned offsets[] = {0u, 8u, 4u};
    static const unsigned values[] = {1800u, 7u, 1u};
    initial_state();
    CHECK(venus_rpmh_touch(1u) == 0);
    CHECK(m.maps == 4u && m.triggers == 3u && m.acknowledgements == 3u);
    CHECK(!m.inflight && !rh_poisoned && vr_attempted && rh_lock == 0u);
    for (unsigned i = 0; i < 3u; ++i) {
        CHECK(m.command_log[i].slot == m.allowed_slot && m.command_log[i].msg == M_ACK);
        CHECK(m.command_log[i].address == m.target + offsets[i]);
        CHECK(m.command_log[i].value == values[i]);
    }
    for (unsigned t = 0; t < 8u; ++t) {
        if (t == m.allowed_slot) { continue; }
        CHECK(!memcmp(&m.tcs[(t * M_STRIDE + 0x10u) / 4u],
            &m.initial_tcs[(t * M_STRIDE + 0x10u) / 4u], M_STRIDE - 0x10u));
    }
    static const unsigned restored[] = {M_CONTROL, M_ENABLE, M_WAIT, M_MSG, M_ADDR, M_DATA};
    for (unsigned i = 0; i < sizeof(restored) / sizeof(restored[0]); ++i) {
        unsigned off = m.allowed_slot * M_STRIDE + restored[i];
        CHECK(m.tcs[off / 4u] == m.initial_tcs[off / 4u]);
    }
    CHECK(m.tcs[M_IRQ_EN / 4u] == m.initial_tcs[M_IRQ_EN / 4u]);
    CHECK(m.tcs[M_IRQ_STATUS / 4u] == m.initial_tcs[M_IRQ_STATUS / 4u]);
    CHECK(!memcmp(m.gic, m.initial_gic, sizeof(m.gic)));
    CHECK(m.write_log[0].offset == m.allowed_slot * M_STRIDE + M_CONTROL);
    CHECK(m.write_log[m.writes - 1u].offset == m.allowed_slot * M_STRIDE + M_DATA);
    CHECK(m.guard_checks >= 11u && !m.source_suppressed_completions);
    no_repeat(1u);
    pass();
}

static void
add_duplicate(unsigned header)
{
    db_header(header, 4u, M_ENTRY1, 1u, M_AUX1, 0x100u);
    db_entry(M_ENTRY1, target_name, m.target, 3u, sizeof(aux_bytes));
    memcpy(m.db + M_AUX1 + 3u, aux_bytes, sizeof(aux_bytes));
}

static void
test_gates(void)
{
    for (unsigned field = 0; field < 6u; ++field) {
        begin_indexed("missing required boot argument has zero MMIO", field);
        m.boot_present[field] = false;
        CHECK(venus_rpmh_touch(1u) == EINVAL);
        CHECK(!m.maps && !m.reads && !m.writes && !vr_attempted);
        pass();
        begin_indexed("noncanonical boot argument has zero MMIO", field);
        m.boot[field] = 4u;
        CHECK(venus_rpmh_touch(1u) == EINVAL);
        CHECK(!m.maps && !m.reads && !m.writes && !vr_attempted);
        pass();
    }
    begin("vote must be boolean and match explicit vdd level");
    CHECK(venus_rpmh_touch(2u) == EINVAL);
    CHECK(venus_rpmh_touch(0u) == EINVAL);
    CHECK(!m.maps && !m.writes && !vr_attempted); pass();
    begin("read-only diagnosis reads identity and snapshots with zero writes");
    m.boot[5] = 1u;
    CHECK(venus_rpmh_touch(0u) == 0);
    CHECK(m.maps == 3u && m.reads > 0u && !m.writes && !m.triggers);
    CHECK(!rh_poisoned && vr_attempted); no_repeat(0u); pass();
    begin("shared lock denies reentry before any MMIO");
    rh_lock = 1u;
    CHECK(venus_rpmh_touch(1u) == EBUSY && rh_lock == 1u);
    CHECK(!m.maps && !m.reads && !m.writes); pass();
    begin("prior poison denies all new MMIO");
    rh_poisoned = true;
    CHECK(venus_rpmh_touch(1u) == EIO);
    CHECK(!m.maps && !m.reads && !m.writes && rh_lock == 0u); pass();
    for (unsigned venus = 1; venus <= 2u; ++venus) {
        begin_indexed("Apollo public entrypoints reject Venus before MMIO", venus);
        m.boot[0] = venus;
        CHECK(sweet_rpmh_vreg_enable("ldoc11", 3000u) == ENODEV);
        CHECK(sweet_rpmh_wifi_power() == ENODEV);
        CHECK(!m.maps && !m.reads && !m.writes && rh_lock == 0u); pass();
    }
}

static void
test_geometry_db(void)
{
    static const unsigned bad_geometry[][3] = {
        {0, 8, 4}, {3, 8, 4}, {255, 8, 4}, {2, 0, 4}, {2, 7, 4},
        {2, 33, 4}, {2, 63, 4}, {2, 8, 0}, {2, 8, 17}, {2, 8, 31}
    };
    for (unsigned i = 0; i < sizeof(bad_geometry) / sizeof(bad_geometry[0]); ++i) {
        begin_indexed("unsupported legacy geometry rejects before TCS mapping", i);
        geometry(bad_geometry[i][0], bad_geometry[i][1], bad_geometry[i][2]);
        rejected(ENODEV); CHECK(m.maps == 1u);
    }
    for (unsigned which = 0; which < 3u; ++which) {
        begin_indexed("all-one RSC identity field rejects before writes", which);
        m.rsc[which == 2u ? 3u : which] = UINT32_MAX;
        rejected(ENODEV);
    }
    static const unsigned mapping[] = {M_RSC_PA, M_TCS_PA, M_DB_PA};
    for (unsigned i = 0; i < 3u; ++i) {
        begin_indexed("failed mapping does not access or write unmapped peripheral", i);
        m.map_failure = mapping[i]; rejected(ENOMEM); CHECK(m.maps == i + 1u);
    }
    for (unsigned which = 0; which < 4u; ++which) {
        begin_indexed("unsupported cmd-db version magic standalone reserved flags", which);
        if (which == 0) { put32(0u, 2u); }
        if (which == 1) { put32(4u, 0u); }
        if (which >= 2) { put32(140u, which == 2u ? 1u : 2u); }
        rejected(EINVAL);
    }
    for (unsigned which = 0; which < 4u; ++which) {
        begin_indexed("ldoc2 requires an exact eight-byte padded identifier", which);
        if (which == 0) { m.db[M_ENTRY0 + 4u] = '3'; }
        if (which == 1) { m.db[M_ENTRY0 + 5u] = '0'; }
        if (which == 2) { m.db[M_ENTRY0 + 7u] = 'x'; }
        if (which == 3) { m.db[M_ENTRY0 + 3u] = 0; }
        rejected(ENODEV);
    }
    for (unsigned which = 0; which < 5u; ++which) {
        begin_indexed("invalid VRM slave or target address rejects", which);
        if (which == 0) { put16(8u, 3u); }
        if (which == 1) { put32(M_ENTRY0 + 16u, 0u); }
        if (which == 2) { put32(M_ENTRY0 + 16u, 0x50000u); }
        if (which == 3) { put32(M_ENTRY0 + 16u, m.target + 1u); }
        if (which == 4) { put32(M_ENTRY0 + 16u, UINT32_MAX); }
        rejected(EINVAL);
    }
    for (unsigned which = 0; which < 5u; ++which) {
        begin_indexed("bad cmd-db header or auxiliary bounds reject", which);
        if (which == 0) { put16(8u, 6u); }
        if (which == 1) { put16(10u, M_ENTRY0 - M_DB_HEADER + 1u); }
        if (which == 2) { put16(14u, 0xffffu); }
        if (which == 3) { put16(M_ENTRY0 + 22u, 0xffffu); put16(M_ENTRY0 + 20u, 0xffffu); }
        if (which == 4) {
            put16(14u, 2u);
            uint8_t other[8] = {'o','t','h','e','r',0,0,0};
            db_entry(M_ENTRY0 + 24u, other, 0x50000u, 0xffffu, 0xffffu);
        }
        rejected(EINVAL);
    }
    for (unsigned which = 0; which < 6u; ++which) {
        begin_indexed("conflicting duplicate target metadata or auxiliary bytes reject", which);
        add_duplicate(1u);
        if (which == 0) { put32(M_ENTRY1 + 16u, m.target + 16u); }
        if (which == 1) { put32(M_ENTRY1 + 8u, 1u); }
        if (which == 2) { put32(M_ENTRY1 + 12u, 1u); }
        if (which == 3) { put16(8u + 16u + 8u, 0x101u); }
        if (which == 4) { put16(M_ENTRY1 + 20u, 4u); }
        if (which == 5) { m.db[M_AUX1 + 7u] ^= 1u; }
        rejected(EINVAL);
    }
    begin("consistent duplicate after an empty header and unaligned auxiliary bytes is accepted");
    add_duplicate(3u); success();
    begin("zero-length consistent duplicate auxiliary data is accepted");
    add_duplicate(1u); put16(M_ENTRY0 + 20u, 0u); put16(M_ENTRY1 + 20u, 0u); success();
    begin("legacy major1 one-command capacity is sufficient for sequential transactions");
    geometry(1u, 8u, 1u); success();
    begin("legacy capacity32 ncpt16 stays inside the eight DT-assigned slots");
    geometry(2u, 32u, 16u); success();
    begin("resource address is taken from the database including VRM routing bits");
    m.target = 0x0124d230u; put32(M_ENTRY0 + 16u, m.target); success();
}

static void
test_ownership(void)
{
    static const unsigned mutation_offsets[] = {
        M_IRQ_EN, M_IRQ_STATUS, M_CONTROL, M_IDLE, M_ENABLE, M_WAIT,
        M_MSG, M_ADDR, M_DATA, M_CMD_STATUS, M_RESP
    };
    for (unsigned i = 0; i < sizeof(mutation_offsets) / sizeof(mutation_offsets[0]); ++i) {
        begin_indexed("snapshot drift is rejected before all writes", i);
        m.change_snapshot = true;
        m.snapshot_offset = mutation_offsets[i];
        m.snapshot_value = m.tcs[m.snapshot_offset / 4u] ^ 1u;
        rejected(EBUSY); CHECK(m.snapshot_changed);
    }
    begin("snapshot includes enabled nonzero command slots");
    geometry(2u, 8u, 8u);
    *treg(7u, M_ENABLE) = 1u << 5;
    *treg(7u, M_ADDR + 5u * M_CMD_STRIDE) = 0x51000u;
    m.change_snapshot = true; m.snapshot_offset = 7u * M_STRIDE + M_DATA + 5u * M_CMD_STRIDE;
    m.snapshot_value = 123u; rejected(EBUSY);
    begin("IRQ enable drift after stable snapshots has zero writes");
    m.drift_irq_before_write = true; rejected(EBUSY);
    for (unsigned t = 0; t < 2u; ++t) {
        begin_indexed("any busy ACTIVE slot is an unknown owner", t);
        *treg(t, M_IDLE) = 0u; rejected(EBUSY);
        begin_indexed("unknown ACTIVE control bit rejects even if another slot is empty", t);
        *treg(t, M_CONTROL) = M_AMC | M_TRIGGER; rejected(EBUSY);
    }
    for (unsigned t = 0; t < 8u; ++t) {
        begin_indexed("same-resource command in ACTIVE SLEEP or WAKE blocks all writes", t);
        *treg(t, M_ENABLE) = 1u << 2;
        *treg(t, M_ADDR + 2u * M_CMD_STRIDE) = m.target + (t % 4u) * 4u;
        rejected(EBUSY);
    }
    for (unsigned which = 0; which < 6u; ++which) {
        begin_indexed("unreadable snapshot header or invalid command mask rejects", which);
        if (which == 0) { m.tcs[M_IRQ_EN / 4u] = UINT32_MAX; }
        if (which == 1) { m.tcs[M_IRQ_STATUS / 4u] = UINT32_MAX; }
        if (which == 2) { *treg(0u, M_CONTROL) = UINT32_MAX; }
        if (which == 3) { *treg(7u, M_IDLE) = UINT32_MAX; }
        if (which == 4) { *treg(3u, M_ENABLE) = 1u << 4; }
        if (which == 5) { *treg(4u, M_WAIT) = 1u << 4; }
        rejected(EIO);
    }
    static const unsigned unreadable_command[] = {M_MSG, M_ADDR, M_CMD_STATUS};
    static const unsigned occupied_slots[] = {0u, 2u, 7u};
    for (unsigned i = 0; i < 3u; ++i) {
        for (unsigned j = 0; j < 3u; ++j) {
            begin_indexed("enabled command identity or status all-one is unknown ownership", i * 3u + j);
            unsigned t = occupied_slots[i];
            *treg(t, M_ENABLE) = 1u;
            *treg(t, unreadable_command[j]) = UINT32_MAX;
            rejected(EIO);
        }
    }
    begin("unused stale command status and response all-one cannot replace fresh ACK");
    *treg(0u, M_CMD_STATUS) = UINT32_MAX; *treg(0u, M_RESP) = UINT32_MAX; success();
    begin("enabled unrelated DATA and RESP all-one are not invented hardware faults");
    *treg(0u, M_ENABLE) = 1u;
    *treg(0u, M_DATA) = UINT32_MAX; *treg(0u, M_RESP) = UINT32_MAX;
    m.allowed_slot = 1u; success();
    begin("both ACTIVE slots with retained commands are not overwritten");
    *treg(0u, M_ENABLE) = 1u; *treg(1u, M_ENABLE) = 1u; rejected(EBUSY);
    begin("both ACTIVE slots with stale IRQs have zero writes and no W1C");
    m.tcs[M_IRQ_STATUS / 4u] |= 3u; rejected(EBUSY);
    begin("retained WAIT blocks that slot without changing it");
    *treg(0u, M_WAIT) = 1u; m.allowed_slot = 1u; success();
    begin("stale IRQ and unrelated payload in slot0 select only empty slot1");
    *treg(0u, M_ENABLE) = 1u; m.tcs[M_IRQ_STATUS / 4u] |= 1u;
    m.allowed_slot = 1u; *treg(1u, M_CONTROL) = M_AMC; success();
    begin("unrelated SLEEP WAKE payloads remain byte-for-byte unchanged");
    *treg(2u, M_ENABLE) = 1u; *treg(6u, M_ENABLE) = 2u;
    *treg(6u, M_ADDR + M_CMD_STRIDE) = 0x52000u; success();
    begin("success preserves all inherited source enables and restores inherited AMC");
    *treg(0u, M_CONTROL) = M_AMC; success();
    begin("disabled slot0 source is untouched and only enabled empty slot1 is selected");
    m.tcs[M_IRQ_EN / 4u] &= ~1u; m.allowed_slot = 1u; success();
    begin("only enabled ACTIVE0 is used without unmasking disabled ACTIVE1");
    m.tcs[M_IRQ_EN / 4u] &= ~2u; success();
    begin("both ACTIVE source bits clear reject before any hardware write");
    m.tcs[M_IRQ_EN / 4u] &= ~3u; rejected(EBUSY); CHECK(!m.mapped[3]);
    begin("all source enables zero reject even with stale complete status");
    m.tcs[M_IRQ_EN / 4u] = 0u; rejected(EBUSY); CHECK(!m.mapped[3]);
    begin("enabled occupied ACTIVE1 cannot make disabled empty ACTIVE0 usable");
    m.tcs[M_IRQ_EN / 4u] &= ~1u; *treg(1u, M_ENABLE) = 1u; rejected(EBUSY);
}

static void
failed_transaction(enum completion plan, unsigned failure_at, bool frozen)
{
    begin_indexed("failed ACK quarantines and never submits later commands", (unsigned)plan * 10u + failure_at);
    m.plan[failure_at - 1u] = plan; m.freeze_clock = frozen;
    CHECK(venus_rpmh_touch(1u) == ETIMEDOUT);
    CHECK(m.triggers == failure_at && m.acknowledgements == failure_at - 1u);
    CHECK(rh_poisoned && vr_attempted && rh_lock == 0u && m.inflight);
    CHECK(m.tcs[M_IRQ_EN / 4u] & 1u);
    CHECK(m.write_log[m.writes - 1u].offset == M_CONTROL);
    CHECK(m.write_log[m.writes - 1u].value == (M_AMC | M_TRIGGER));
    CHECK(m.delay_calls <= 100010u && m.delay_us <= 1000200u);
    if (frozen) { CHECK(m.poll_reads == 100000u && m.now_ns == 0u); }
    no_repeat(1u); pass();
}

static void
test_failures(void)
{
    for (enum completion p = C_NO_FRESH_IRQ; p <= C_STATUS_ONES; p = (enum completion)(p + 1)) {
        failed_transaction(p, 1u, false);
    }
    failed_transaction(C_TIMEOUT, 2u, false);
    failed_transaction(C_TIMEOUT, 3u, false);
    failed_transaction(C_TIMEOUT, 1u, true);
    begin("deadline bounds polling even when fewer than the iteration cap elapse");
    m.plan[0] = C_TIMEOUT; m.clock_step_ns = 250000000u;
    CHECK(venus_rpmh_touch(1u) == ETIMEDOUT && m.poll_reads <= 5u);
    CHECK(m.triggers == 1u && rh_poisoned); no_repeat(1u); pass();
    static const unsigned ignored[] = {M_CONTROL, M_MSG, M_ADDR, M_DATA, M_ENABLE};
    for (unsigned i = 0; i < sizeof(ignored) / sizeof(ignored[0]); ++i) {
        begin_indexed("ignored setup write fails readback before trigger with no retry", i);
        m.ignore_write_offset = ignored[i]; *treg(0u, M_CONTROL) = M_AMC;
        CHECK(venus_rpmh_touch(1u) == EIO);
        CHECK(!m.triggers && rh_poisoned && m.delay_calls <= 1001u);
        no_repeat(1u); pass();
    }
    begin("slot becomes busy after stable snapshots: zero writes or trigger");
    m.busy_before_write = true; rejected(EBUSY);
    begin("late IRQ before trigger is neither treated as ACK nor cleared");
    m.late_irq_before_trigger = true;
    CHECK(venus_rpmh_touch(1u) == EBUSY && !m.triggers && !m.acknowledgements);
    CHECK(m.tcs[M_IRQ_STATUS / 4u] & 1u); CHECK(rh_poisoned); no_repeat(1u); pass();
    begin("ignored W1C after valid ACK stops before the second command");
    m.ignore_irq_clear = true;
    CHECK(venus_rpmh_touch(1u) == EIO && m.triggers == 1u && !m.acknowledgements);
    CHECK(rh_poisoned && (m.tcs[M_IRQ_STATUS / 4u] & 1u));
    CHECK(m.delay_calls <= 1002u); no_repeat(1u); pass();
    begin("ignored cleanup enable write stops after first ACK without next trigger");
    m.ignore_cleanup_enable = true;
    CHECK(venus_rpmh_touch(1u) == EIO && m.triggers == 1u && !m.acknowledgements);
    CHECK(rh_poisoned); no_repeat(1u); pass();
    begin("failed final command restore retains poison despite three accepted votes");
    m.ignore_final_command_restore = true;
    CHECK(venus_rpmh_touch(1u) == EIO && m.triggers == 3u && m.acknowledgements == 3u);
    CHECK(rh_poisoned && (m.tcs[M_IRQ_EN / 4u] & 1u)); no_repeat(1u); pass();
}

static void
test_source_gate_model(void)
{
    for (unsigned enabled = 0; enabled < 2u; ++enabled) {
        begin_indexed("peripheral completion IRQ depends on inherited source enable", enabled);
        m.tcs[M_IRQ_EN / 4u] = enabled;
        m.tcs[M_IRQ_STATUS / 4u] = 0u;
        m.triggers = 1u;
        m.inflight = true;
        *treg(0u, M_IDLE) = 0u;
        *treg(0u, M_CMD_STATUS) = 0x10101u; /* same stale status as 0146 */
        hardware_poll();
        CHECK(m.tcs[M_IRQ_STATUS / 4u] == 0u);
        CHECK(*treg(0u, M_CMD_STATUS) == 0x10101u);
        hardware_poll();
        CHECK(*treg(0u, M_IDLE) == 1u);
        CHECK((*treg(0u, M_CMD_STATUS) & (M_ISSUED | M_COMPLETE)) == (M_ISSUED | M_COMPLETE));
        CHECK(m.tcs[M_IRQ_STATUS / 4u] == enabled);
        CHECK(m.valid_completion == (enabled != 0u));
        CHECK(m.source_suppressed_completions == (enabled ? 0u : 1u));
        CHECK(!m.maps && !m.writes); pass();
    }
}

static void
test_gic_preflight(void)
{
    begin("GIC mapping failure rejects before all writes and cannot retry");
    m.map_failure = M_GICD_PA; rejected(EBUSY); CHECK(m.maps == 4u && !m.gic_reads);
    begin("all-zero GIC window cannot prove that INTID37 exists");
    memset(m.gic, 0, sizeof(m.gic)); rejected(EBUSY);
    begin("all-one GIC window rejects before all writes");
    memset(m.gic, 0xff, sizeof(m.gic)); rejected(EBUSY);
    static const unsigned required[] = {M_G_CTLR, M_G_TYPER, M_G_IIDR, M_G_ENABLE, M_G_ACTIVE};
    for (unsigned i = 0; i < sizeof(required) / sizeof(required[0]); ++i) {
        begin_indexed("all-one required GIC register rejects before all writes", i);
        m.gic[required[i] / 4u] = UINT32_MAX; rejected(EBUSY);
    }
    begin("GIC typer with zero low capacity bits rejects despite other valid bits");
    m.gic[M_G_TYPER / 4u] &= ~31u; rejected(EBUSY);
    begin("GIC distributor RWP rejects before all writes");
    m.gic[M_G_CTLR / 4u] |= 0x80000000u; rejected(EBUSY);
    begin("NS-enabled SPI37 rejects without changing its GIC enable");
    m.gic[M_G_ENABLE / 4u] |= M_G_SPI37; rejected(EBUSY);
    begin("NS-active SPI37 rejects without changing its GIC active state");
    m.gic[M_G_ACTIVE / 4u] |= M_G_SPI37; rejected(EBUSY);
    begin("GIC minimum capacity for INTID37 with RAZ group fields is accepted");
    m.gic[M_G_TYPER / 4u] = 1u; success();
    begin("zero ctlr and iidr are accepted with valid typer and NS mask evidence");
    m.gic[M_G_CTLR / 4u] = m.gic[M_G_IIDR / 4u] = 0u; success();
    begin("unrelated NS enables actives and diagnostic pending bits remain unchanged");
    m.gic[M_G_ENABLE / 4u] = m.gic[M_G_ACTIVE / 4u] = UINT32_MAX & ~M_G_SPI37;
    m.gic[M_G_PENDING / 4u] = UINT32_MAX; success();
    begin("security group and modifier values are diagnostic rather than ownership gates");
    m.gic[M_G_GROUP / 4u] = UINT32_MAX;
    m.gic[M_G_GROUPMOD / 4u] = M_G_SPI37; success();
    begin("closing chosen source after stable snapshots stops before all writes");
    m.fault_point = F_AFTER_SNAPSHOT; m.fault_target = F_SOURCE_OFF;
    rejected(EBUSY); CHECK(m.fault_applied);
    begin("read-only power diagnosis does not map or depend on GIC delivery state");
    m.boot[5] = 1u; m.map_failure = M_GICD_PA;
    CHECK(venus_rpmh_touch(0u) == 0);
    CHECK(m.maps == 3u && !m.mapped[3] && !m.gic_reads && !m.writes);
    no_repeat(0u); pass();
}

static void
check_frozen(int expected, unsigned triggers, unsigned accepted)
{
    CHECK(venus_rpmh_touch(1u) == expected);
    CHECK(m.fault_applied && m.triggers == triggers && m.acknowledgements == accepted);
    CHECK(rh_poisoned && vr_attempted && rh_lock == 0u);
    no_repeat(1u); pass();
}

static void
test_irq_guard_drift(void)
{
    static const enum fault_target transition_faults[] = {
        F_SOURCE_OFF, F_OTHER_SOURCE_DRIFT, F_GIC_ENABLE, F_GIC_ACTIVE, F_GIC_RWP
    };
    for (unsigned command = 1u; command <= 3u; ++command) {
        for (unsigned j = 0; j < sizeof(transition_faults) / sizeof(transition_faults[0]); ++j) {
            begin_indexed("source or NS drift during setup prevents that command trigger", command * 10u + j);
            m.fault_point = F_BEFORE_TRIGGER; m.fault_target = transition_faults[j];
            m.fault_command = command;
            check_frozen(EBUSY, command - 1u, command - 1u);
            CHECK(!m.inflight);
        }
    }
    for (enum fault_target target = F_SOURCE_OFF; target <= F_GIC_ACTIVE_ONES;
        target = (enum fault_target)(target + 1)) {
        begin_indexed("no-IRQ polling rechecks source and NS conditions every64 iterations", (unsigned)target);
        m.fault_point = F_POLL; m.fault_target = target; m.fault_poll = 2u;
        m.plan[0] = C_TIMEOUT;
        check_frozen(ETIMEDOUT, 1u, 0u);
        CHECK(m.fault_applied_at_poll == 2u && m.poll_reads == 65u);
        CHECK(m.inflight && m.write_log[m.writes - 1u].value == (M_AMC | M_TRIGGER));
    }
    static const enum fault_target first_poll_faults[] = {F_SOURCE_OFF, F_GIC_RWP, F_GIC_ACTIVE};
    for (unsigned j = 0; j < sizeof(first_poll_faults) / sizeof(first_poll_faults[0]); ++j) {
        begin_indexed("first post-trigger poll rechecks delivery conditions", j);
        m.fault_point = F_POLL; m.fault_target = first_poll_faults[j]; m.fault_poll = 1u;
        m.plan[0] = C_TIMEOUT;
        check_frozen(ETIMEDOUT, 1u, 0u); CHECK(m.poll_reads == 1u);
    }
    for (enum fault_target target = F_OTHER_SOURCE_DRIFT; target <= F_GIC_ACTIVE_ONES;
        target = (enum fault_target)(target + 1)) {
        begin_indexed("fresh IRQ cannot be accepted after source or NS guard changes", (unsigned)target);
        m.fault_point = F_COMPLETION; m.fault_target = target;
        check_frozen(ETIMEDOUT, 1u, 0u);
        CHECK(m.poll_reads == 2u && (m.tcs[M_IRQ_STATUS / 4u] & 1u));
        CHECK(m.valid_completion && m.inflight);
        CHECK(m.write_log[m.writes - 1u].value == (M_AMC | M_TRIGGER));
    }
    begin("source closing at completion yields issued complete idle but no fresh IRQ as on0146");
    m.fault_point = F_COMPLETION; m.fault_target = F_SOURCE_OFF;
    check_frozen(ETIMEDOUT, 1u, 0u);
    CHECK(m.source_suppressed_completions == 1u && !(m.tcs[M_IRQ_STATUS / 4u] & 1u));
    CHECK(*treg(0u, M_IDLE) == 1u);
    CHECK((*treg(0u, M_CMD_STATUS) & (M_ISSUED | M_COMPLETE)) == (M_ISSUED | M_COMPLETE));
    CHECK(m.poll_reads == 65u && !m.valid_completion && m.inflight);
    for (unsigned command = 1u; command <= 2u; ++command) {
        for (unsigned j = 0; j < sizeof(transition_faults) / sizeof(transition_faults[0]); ++j) {
            begin_indexed("drift after accepted ACK stops before the next command writes", command * 10u + j);
            m.fault_point = F_AFTER_ACK; m.fault_target = transition_faults[j];
            m.fault_command = command;
            check_frozen(EBUSY, command, command);
            CHECK(!m.inflight && m.write_log[m.writes - 1u].offset == M_IRQ_CLEAR);
        }
    }
    for (enum fault_target target = F_SOURCE_OFF; target <= F_GIC_ACTIVE_ONES;
        target = (enum fault_target)(target + 1)) {
        begin_indexed("final guard retains poison if delivery state changed after all ACKs", (unsigned)target);
        m.fault_point = F_FINAL_RESTORE; m.fault_target = target;
        check_frozen(EIO, 3u, 3u);
        CHECK(!m.inflight && m.write_log[m.writes - 1u].offset == M_DATA);
    }
}

int
main(void)
{
    test_source_gate_model();
    test_gates();
    test_geometry_db();
    test_ownership();
    test_failures();
    test_gic_preflight();
    test_irq_guard_drift();
    printf("%u RPMh contract cases passed; %u model and result checks; no device I/O\n", test_count, check_count);
    return 0;
}
