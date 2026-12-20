#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "SweetTouchGeometry.h"
#include "venus_cpufreq_test_shim.h"
#include "venus_cpufreq.h"
#include "dev/venus_gpu/venus_gmu_dependencies.h"

/* ---- 0179 big-cores-first helper contract (mirrors SweetCPU.cpp + sched_prim.c) ---- */
static bool
test_bigfirst_compute_mask(const uint32_t *mpidrs, unsigned count,
    uint64_t *little_out, unsigned *big_out)
{
    if (!mpidrs || !little_out || !big_out || count == 0u || count > 64u) return false;
    uint64_t little = 0;
    unsigned big = 0;
    for (unsigned i = 0; i < count; i++) {
        if (((mpidrs[i] >> 8) & 0xffu) < 4u) little |= 1ULL << i;
        else big++;
    }
    if (little == 0 || big == 0) return false;
    *little_out = little;
    *big_out = big;
    return true;
}

static int
msb_bit(uint64_t m)
{
    if (m == 0) return -1;
    return 63 - __builtin_clzll(m);
}

static int
lsb_bit(uint64_t m)
{
    if (m == 0) return -1;
    return __builtin_ctzll(m);
}

static int
pick_cpu(uint64_t map, uint64_t little_mask, int pri)
{
    if (little_mask == 0) return lsb_bit(map);
    uint64_t big = map & ~little_mask, little = map & little_mask;
    if (pri >= 31) return big != 0 ? msb_bit(big) : lsb_bit(map);
    return little != 0 ? lsb_bit(little) : lsb_bit(map);
}

static void
test_0179(void)
{
    uint64_t little = 0;
    unsigned big = 0;
    /* Dual A55: homogeneous -> disabled */
    uint32_t dual_a55[2] = {0x0, 0x100};
    assert(!test_bigfirst_compute_mask(dual_a55, 2, &little, &big));

    /* A78 pair (0x11): cpu0 little, cpu1 big */
    uint32_t a78_pair[2] = {0x0, 0x400};
    assert(test_bigfirst_compute_mask(a78_pair, 2, &little, &big));
    assert(little == 0x1ULL && big == 1u);
    assert(pick_cpu(0x3ULL, little, 31) == 1); /* UI -> A78 */
    assert(pick_cpu(0x3ULL, little, 20) == 0); /* background -> A55 */
    assert(pick_cpu(0x1ULL, little, 31) == 0); /* fallback when A78 busy -> A55 */

    /* Big5 (0xf1): cpu0=A55, cpu1..3=A78, cpu4=X1 */
    uint32_t big5[5] = {0x0, 0x400, 0x500, 0x600, 0x700};
    assert(test_bigfirst_compute_mask(big5, 5, &little, &big));
    assert(little == 0x1ULL && big == 4u);
    assert(pick_cpu(0x1fULL, little, 47) == 4); /* RT/UI -> X1 first */
    assert(pick_cpu(0x0fULL, little, 31) == 3); /* X1 busy -> A78 */
    assert(pick_cpu(0x1fULL, little, 4) == 0);  /* background -> A55 */

    /* All 8 (0xff): cpu0..3=A55, cpu4..6=A78, cpu7=X1 */
    uint32_t all8[8] = {0x0, 0x100, 0x200, 0x300, 0x400, 0x500, 0x600, 0x700};
    assert(test_bigfirst_compute_mask(all8, 8, &little, &big));
    assert(little == 0x0fULL && big == 4u);
    assert(pick_cpu(0xffULL, little, 31) == 7); /* X1 first */
    assert(pick_cpu(0x7fULL, little, 31) == 6); /* A78 next */
    assert(pick_cpu(0xffULL, little, 10) == 0); /* background -> A55 */
    puts("PASS 0179 big-cores-first scheduler routing");
}

/* ---- 0180 Venus 1125x2436 -> 1440x3200 scaled fit & touch geometry ---- */
static void
test_0180(void)
{
    struct sweet_touch_geometry g;
    struct sweet_touch_point p;

    /* Default (venus_fit=0) keeps 1440x3200 1:1 */
    assert(sweet_touch_geometry_init_ex(&g, 1440, 3200, 0, 0));
    assert(g.logical_w == 1440 && g.logical_h == 3200 && g.fit_h == 0 && g.fit_band == 0);

    /* Opt-in venus_fit=1 maps 1440x3200 -> 1125x2436 with 41px bands, 3118px active height */
    assert(sweet_touch_geometry_init_ex(&g, 1440, 3200, 0, 1));
    assert(g.logical_w == 1125 && g.logical_h == 2436);
    assert(g.fit_h == 3118 && g.fit_band == 41);

    /* Native=1 overrides fit */
    struct sweet_touch_geometry gn;
    assert(sweet_touch_geometry_init_ex(&gn, 1440, 3200, 1, 1));
    assert(gn.logical_w == 1440 && gn.logical_h == 3200 && gn.fit_h == 0);

    /* Corners & center mapping */
    assert(sweet_touch_geometry_point(&g, 0, 0, &p));
    assert(p.nx == 0 && p.ny == 0 && p.from_edge == 1);

    assert(sweet_touch_geometry_point(&g, 720, 1600, &p));
    assert(p.nx == 32768 && p.ny >= 32740 && p.ny <= 32796 && p.from_edge == 0);

    assert(sweet_touch_geometry_point(&g, 1439, 3199, &p));
    assert(p.nx < 65536 && p.ny < 65536 && p.ny >= 65500 && p.from_edge == 1);

    /* Sweep every physical pixel (bounds + monotonicity) */
    int32_t prev_nx = -1;
    for (int32_t x = 0; x < 1440; x++) {
        assert(sweet_touch_geometry_point(&g, x, 1600, &p));
        assert(p.nx >= prev_nx && p.nx >= 0 && p.nx < 65536);
        prev_nx = p.nx;
    }
    int32_t prev_ny = -1;
    for (int32_t y = 0; y < 3200; y++) {
        assert(sweet_touch_geometry_point(&g, 720, y, &p));
        assert(p.ny >= prev_ny && p.ny >= 0 && p.ny < 65536);
        prev_ny = p.ny;
    }

    /* Check exact 32/25 framebuffer x-map bounds */
    for (uint32_t px = 0; px < 1440u; px++) {
        uint32_t lx = (px * 25u) / 32u;
        assert(lx < 1125u);
    }
    assert((1439u * 25u) / 32u == 1124u);
    assert((3117u * 25u) / 32u == 2435u);
    puts("PASS 0180 Venus 1125x2436 scaled fit and inverse touch geometry");
}

/* ---- 0182 Lucid 5LPE HWFSM vote-mode GPLL0 decode ---- */
static void
test_0182(void)
{
    struct v164_pll_decoded d;
    /* SM8350 GPLL0 = 600 MHz: L=0x1f (31), ALPHA=0x4000 (0.25) -> 31.25 * 19.2MHz = 600MHz */
    /* Case 1: HWFSM vote_mode (USER BIT(21)), locked (MODE BIT(31)), apps vote=1, OPMODE=0 (STANDBY) */
    struct v164_pll_raw hw_voted = { .words = {
        (1u << 31),       /* MODE: LOCK_DET=1, OUTCTRL=0 */
        31u,              /* L=31 */
        (1u << 21) | (1u << 8), /* USER_CTL: ENABLE_VOTE_RUN=1, post_div=1 */
        0u,               /* OPMODE: 0 (SW STANDBY in HWFSM mode) */
        0x4000u,          /* ALPHA: 0.25 */
        1u,               /* APCS GPLL0 vote=1 */
        0u
    } };
    assert(v164_pll_decode(&hw_voted, V164_XO_NOMINAL_HZ, &d) == VG2_OK);
    assert(d.main_hz == 600000000u && d.div_hz == 300000000u);
    assert(d.vote_mode && d.locked && d.apps_vote_observed && d.output_enabled);

    /* Case 2: HWFSM vote_mode, locked, but apps vote=0 -> output_enabled stays false when op=0 */
    struct v164_pll_raw hw_unvoted = hw_voted;
    hw_unvoted.words[5] = 0u;
    assert(v164_pll_decode(&hw_unvoted, V164_XO_NOMINAL_HZ, &d) == VG2_OK);
    assert(d.vote_mode && d.locked && !d.apps_vote_observed && !d.output_enabled);

    /* Case 3: SW mode (vote_mode=0) still requires MODE BIT(0) && OPMODE BIT(0) */
    struct v164_pll_raw sw_off = hw_voted;
    sw_off.words[2] = (1u << 8); /* vote_mode=0 */
    assert(v164_pll_decode(&sw_off, V164_XO_NOMINAL_HZ, &d) == VG2_OK);
    assert(!d.vote_mode && !d.output_enabled);

    struct v164_pll_raw sw_on = sw_off;
    sw_on.words[0] |= 1u;
    sw_on.words[3] = 1u;
    assert(v164_pll_decode(&sw_on, V164_XO_NOMINAL_HZ, &d) == VG2_OK);
    assert(!d.vote_mode && d.output_enabled);
    puts("PASS 0182 Lucid 5LPE HWFSM vote-mode GPLL0 decode");
}

/* ---- 0183 Venus 720x1600 -> 1440x3200 2x integer scale ---- */
static void
test_0183(void)
{
    struct sweet_touch_geometry g;
    struct sweet_touch_point p;
    assert(sweet_touch_geometry_init_ex(&g, 1440, 3200, 0, 2));
    assert(g.logical_w == 720 && g.logical_h == 1600);
    assert(g.fit_h == 3200 && g.fit_band == 0);
    assert(sweet_touch_geometry_point(&g, 0, 0, &p));
    assert(p.nx == 0 && p.ny == 0);
    assert(sweet_touch_geometry_point(&g, 720, 1600, &p));
    assert(p.nx == 32768 && p.ny == 32768);
    assert(sweet_touch_geometry_point(&g, 1439, 3199, &p));
    assert(p.nx == 65490 && p.ny == 65515);
    puts("PASS 0183 Venus 720x1600 2x integer scale geometry");
}

/* ---- 0181 multi-domain EPSS CPUfreq ---- */
static uint32_t lut[3][VCF_LUT_MAX];
static uint32_t regs[3][0x400 / sizeof(uint32_t)];
static unsigned map_calls, write_calls, delay_calls;
static uint32_t arg_venus, arg_enable, arg_mask;
static void *nodes[5] = {(void *)1, (void *)2, (void *)3, (void *)4, (void *)5};

int
venus_cpufreq_test_printf(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); int n = vfprintf(stderr, fmt, ap); va_end(ap); return n;
}
int
SecureDTLookupEntry(DTEntry root, const char *path, DTEntry *out)
{
    (void)root;
    if (!strcmp(path, "/soc/qcom,cpufreq-hw")) { *out = nodes[0]; return 0; }
    if (!strcmp(path, "/cpus/cpu0")) { *out = nodes[1]; return 0; }
    if (!strcmp(path, "/cpus/cpu1")) { *out = nodes[2]; return 0; }
    if (!strcmp(path, "/cpus/cpu4")) { *out = nodes[3]; return 0; }
    if (!strcmp(path, "/cpus/cpu7")) { *out = nodes[4]; return 0; }
    return -1;
}
bool
venus_cpufreq_test_prop(DTEntry node, const char *name, const void **out, unsigned int *size)
{
    static const char compat[] = "qcom,cpufreq-hw-epss";
    static const uint32_t row = 4, cells = 2, skip = 0;
    static const uintptr_t reg_epss[6] = {0x18591000, 0x1000, 0x18592000, 0x1000, 0x18593000, 0x1000};
    static const uint32_t m0[1] = {0}, m1[1] = {0x100}, m4[1] = {0x400}, m7[1] = {0x700};
    static const uint32_t d0[3] = {3, 0, 4}, d1[3] = {3, 1, 4}, d2[3] = {3, 2, 4};
    if (node == nodes[0]) {
        if (!strcmp(name, "compatible")) { *out = compat; *size = sizeof(compat); return true; }
        if (!strcmp(name, "qcom,skip-enable-check")) { *out = &skip; *size = 0; return true; }
        if (!strcmp(name, "qcom,lut-row-size")) { *out = &row; *size = 4; return true; }
        if (!strcmp(name, "#freq-domain-cells")) { *out = &cells; *size = 4; return true; }
        if (!strcmp(name, "reg")) { *out = reg_epss; *size = sizeof(reg_epss); return true; }
    }
    if (node == nodes[1]) {
        if (!strcmp(name, "reg")) { *out = m0; *size = 4; return true; }
        if (!strcmp(name, "qcom,freq-domain")) { *out = d0; *size = 12; return true; }
    }
    if (node == nodes[2]) {
        if (!strcmp(name, "reg")) { *out = m1; *size = 4; return true; }
        if (!strcmp(name, "qcom,freq-domain")) { *out = d0; *size = 12; return true; }
    }
    if (node == nodes[3]) {
        if (!strcmp(name, "reg")) { *out = m4; *size = 4; return true; }
        if (!strcmp(name, "qcom,freq-domain")) { *out = d1; *size = 12; return true; }
    }
    if (node == nodes[4]) {
        if (!strcmp(name, "reg")) { *out = m7; *size = 4; return true; }
        if (!strcmp(name, "qcom,freq-domain")) { *out = d2; *size = 12; return true; }
    }
    return false;
}
uint32_t
venus_cpufreq_test_arg(const char *name)
{
    if (!strcmp(name, "venus")) return arg_venus;
    if (!strcmp(name, "venuscpufreq")) return arg_enable;
    if (!strcmp(name, "venuscpufreq_mask")) return arg_mask;
    return 0;
}
vm_offset_t
venus_cpufreq_test_map(uint64_t pa, uint32_t bytes)
{
    assert(bytes == 0x1000u);
    map_calls++;
    if (pa == 0x18591000ULL) return 0x10000ULL;
    if (pa == 0x18592000ULL) return 0x20000ULL;
    if (pa == 0x18593000ULL) return 0x30000ULL;
    assert(0);
    return 0;
}
static unsigned dom_idx(vm_offset_t base) { return (unsigned)((base >> 16) - 1u); }
uint32_t
venus_cpufreq_test_read(vm_offset_t base, uint32_t off)
{
    unsigned d = dom_idx(base);
    if (off >= VCF_LUT_OFFSET && off < VCF_LUT_OFFSET + VCF_LUT_MAX * 4u)
        return lut[d][(off - VCF_LUT_OFFSET) / 4u];
    if (off == VCF_PERF_STATE) return regs[d][VCF_PERF_STATE / 4u];
    if (off == VCF_DOMAIN_STATE) return 0x5eu + d * 0x10u;
    return 0;
}
void
venus_cpufreq_test_write(vm_offset_t base, uint32_t off, uint32_t value)
{
    unsigned d = dom_idx(base);
    assert(off == VCF_PERF_STATE);
    write_calls++;
    regs[d][off / 4u] = value;
}
void venus_cpufreq_test_delay_us(uint32_t us) { assert(us == 1000u); delay_calls++; }

#include "venus_cpufreq.c"

static void
setup_luts(void)
{
    memset(lut, 0, sizeof(lut));
    memset(regs, 0, sizeof(regs));
    /* Domain 0 (A55): 4 cores, max 94*19.2=1804.8 MHz */
    lut[0][0] = (1u << 30) | (4u << 16) | 21u;
    lut[0][1] = (1u << 30) | (4u << 16) | 94u;
    lut[0][2] = lut[0][1];
    /* Domain 1 (A78): 3 cores, max 126*19.2=2419.2 MHz */
    lut[1][0] = (1u << 30) | (3u << 16) | 37u;
    lut[1][1] = (1u << 30) | (3u << 16) | 126u;
    lut[1][2] = lut[1][1];
    /* Domain 2 (X1): 1 core, max 148*19.2=2841.6 MHz */
    lut[2][0] = (1u << 30) | (1u << 16) | 44u;
    lut[2][1] = (1u << 30) | (1u << 16) | 148u;
    lut[2][2] = lut[2][1];
    map_calls = write_calls = delay_calls = 0;
    venus_cpufreq_test_reset_driver_state();
}

static void
test_0181(void)
{
    /* Read-only mode (venuscpufreq=2): maps all 3 domains, 0 writes */
    setup_luts();
    arg_venus = 1; arg_enable = 2; arg_mask = 0;
    venus_cpufreq_init();
    assert(map_calls == 3 && write_calls == 0 && delay_calls == 0);

    /* Big-cores-only mask=6 (domain 1 A78 + domain 2 X1), domain 0 untouched */
    setup_luts();
    arg_venus = 1; arg_enable = 1; arg_mask = 6;
    venus_cpufreq_init();
    assert(map_calls == 2 && write_calls == 2 && delay_calls == 2);
    assert(regs[0][VCF_PERF_STATE / 4u] == 0);
    assert(regs[1][VCF_PERF_STATE / 4u] == 1);
    assert(regs[2][VCF_PERF_STATE / 4u] == 1);

    /* All 3 domains mask=7 */
    setup_luts();
    arg_venus = 1; arg_enable = 1; arg_mask = 7;
    venus_cpufreq_init();
    assert(map_calls == 3 && write_calls == 3 && delay_calls == 3);
    assert(regs[0][VCF_PERF_STATE / 4u] == 1);
    assert(regs[1][VCF_PERF_STATE / 4u] == 1);
    assert(regs[2][VCF_PERF_STATE / 4u] == 1);

    /* Invalid mask=8 rejected with zero MMIO */
    setup_luts();
    arg_venus = 1; arg_enable = 1; arg_mask = 8;
    venus_cpufreq_init();
    assert(map_calls == 0 && write_calls == 0);
    puts("PASS 0181 multi-domain EPSS CPUfreq (readonly, big-only, all-3)");
}

int
main(void)
{
    test_0179();
    test_0180();
    test_0181();
    test_0182();
    test_0183();
    puts("venus performance suite host tests: ok");
    return 0;
}
