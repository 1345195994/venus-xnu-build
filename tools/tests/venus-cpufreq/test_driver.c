#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "venus_cpufreq_test_shim.h"
#include "venus_cpufreq.h"

static uint32_t lut[VCF_LUT_MAX], regs[0x400 / sizeof(uint32_t)];
static unsigned map_calls, read_calls, write_calls, delay_calls;
static uint32_t arg_venus, arg_enable;
static bool bad_dt, stale_readback;
static void *nodes[3] = {(void *)1, (void *)2, (void *)3};

int
venus_cpufreq_test_printf(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); int n = vfprintf(stderr, fmt, ap); va_end(ap); return n;
}
int
SecureDTLookupEntry(DTEntry root, const char *path, DTEntry *out)
{
    (void)root; if (!out) return -1;
    if (!strcmp(path, "/soc/qcom,cpufreq-hw")) *out = nodes[0];
    else if (!strcmp(path, "/cpus/cpu@0")) *out = nodes[1];
    else if (!strcmp(path, "/cpus/cpu@100")) *out = nodes[2];
    else return -1;
    return 0;
}
bool
venus_cpufreq_test_prop(DTEntry node, const char *name, const void **out, unsigned int *size)
{
    static const char good_compat[] = "qcom,cpufreq-hw-epss";
    static const char bad_compat[] = "qcom,cpufreq-hw";
    static const uint32_t row_good = 4, row_bad = 8, cells = 2, skip = 0;
    static const uintptr_t regs_good[6] = {0x18591000, 0x1000, 0x18592000, 0x1000, 0x18593000, 0x1000};
    static const uint32_t cpu0[1] = {0}, cpu1[1] = {0x100};
    static const uint32_t domain_good[3] = {3, 0, 4}, domain_bad[3] = {3, 1, 4};
    if (!out || !size) return false;
    *out = NULL; *size = 0;
    if (node == nodes[0] && !strcmp(name, "compatible")) { *out = bad_dt ? bad_compat : good_compat; *size = (unsigned)(strlen((const char *)*out) + 1u); return true; }
    if (node == nodes[0] && !strcmp(name, "qcom,skip-enable-check")) { *out = &skip; *size = 0; return true; }
    if (node == nodes[0] && !strcmp(name, "qcom,lut-row-size")) { *out = bad_dt ? &row_bad : &row_good; *size = 4; return true; }
    if (node == nodes[0] && !strcmp(name, "#freq-domain-cells")) { *out = &cells; *size = 4; return true; }
    if (node == nodes[0] && !strcmp(name, "reg")) { *out = regs_good; *size = sizeof(regs_good); return true; }
    if (node == nodes[1] && !strcmp(name, "reg")) { *out = cpu0; *size = sizeof(cpu0); return true; }
    if (node == nodes[2] && !strcmp(name, "reg")) { *out = cpu1; *size = sizeof(cpu1); return true; }
    if ((node == nodes[1] || node == nodes[2]) && !strcmp(name, "qcom,freq-domain")) { *out = bad_dt ? domain_bad : domain_good; *size = sizeof(domain_good); return true; }
    return false;
}
uint32_t venus_cpufreq_test_arg(const char *name) { if (!strcmp(name, "venus")) return arg_venus; if (!strcmp(name, "venuscpufreq")) return arg_enable; return 0; }
vm_offset_t venus_cpufreq_test_map(uint64_t pa, uint32_t bytes) { assert(pa == VCF_DOMAIN0_PA && bytes == VCF_DOMAIN_BYTES); map_calls++; return (vm_offset_t)(uintptr_t)regs; }
uint32_t venus_cpufreq_test_read(vm_offset_t base, uint32_t off) { (void)base; read_calls++; if (off >= VCF_LUT_OFFSET && off < VCF_LUT_OFFSET + VCF_LUT_MAX * 4u) return lut[(off - VCF_LUT_OFFSET) / 4u]; if (off == VCF_PERF_STATE) return stale_readback ? 0u : regs[VCF_PERF_STATE / 4u]; if (off == VCF_DOMAIN_STATE) return 0x40u; return 0; }
void venus_cpufreq_test_write(vm_offset_t base, uint32_t off, uint32_t value) { (void)base; assert(off == VCF_PERF_STATE); write_calls++; regs[off / 4u] = value; }
void venus_cpufreq_test_delay_us(uint32_t us) { assert(us == 1000u); delay_calls++; }
#include "venus_cpufreq.c"

static void
reset_state(void)
{
    memset(regs, 0, sizeof(regs)); memset(lut, 0, sizeof(lut));
    /* row2 has fewer active cores and must be treated as boost, not selected. */
    lut[0] = (1u << 30) | (4u << 16) | 0x20u;
    lut[1] = (1u << 30) | (4u << 16) | 0x40u;
    lut[2] = (1u << 30) | (3u << 16) | 0x70u;
    lut[3] = lut[2];
    map_calls = read_calls = write_calls = delay_calls = 0;
    venus_cpufreq_test_reset_driver_state();
    arg_venus = arg_enable = 0; bad_dt = stale_readback = false;
}

int
main(void)
{
    struct vcf_dt_shape dt = {
        .reg_pa = {VCF_DOMAIN0_PA, 0x18592000, 0x18593000}, .reg_size = {0x1000, 0x1000, 0x1000},
        .lut_row_bytes = 4, .freq_domain_cells = 2, .cpu0_domain = {3, 0, 4}, .cpu1_domain = {3, 0, 4},
        .cpu0_mpidr = 0, .cpu1_mpidr = 0x100, .compatible_epss = true, .skip_enable_check = true
    };
    struct vcf_plan plan;
    reset_state();
    assert(vcf_plan(&dt, lut, VCF_LUT_MAX, 0, &plan) == VCF_OK && plan.lut_index == 1 && plan.core_count == 4);
    assert(vcf_dt_exact(&dt));

    reset_state();
    venus_cpufreq_init();
    assert(map_calls == 0 && read_calls == 0 && write_calls == 0 && delay_calls == 0);

    reset_state();
    arg_venus = 1; arg_enable = 1;
    venus_cpufreq_init();
    assert(map_calls == 1 && read_calls == 42 && write_calls == 1 && delay_calls == 1 && regs[VCF_PERF_STATE / 4u] == 1);

    reset_state();
    bad_dt = true; arg_venus = 1; arg_enable = 1;
    venus_cpufreq_init();
    assert(map_calls == 0 && write_calls == 0 && read_calls == 0);

    reset_state();
    stale_readback = true; arg_venus = 1; arg_enable = 1;
    venus_cpufreq_init();
    assert(write_calls == 1 && delay_calls == 1);
    venus_cpufreq_init();
    assert(write_calls == 1 && read_calls == 42);

    puts("venus cpufreq host tests: ok");
    return 0;
}
