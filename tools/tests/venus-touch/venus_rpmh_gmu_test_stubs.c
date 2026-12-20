/*
 * Link-only tripwires for the GMU extension now included in sweet_rpmh.c.
 * The touch suite compiles that complete source and its real owner include,
 * but does not exercise GPU transport, firmware, dependencies or clocks.
 * Every unrelated external dependency aborts if accidentally reached; none
 * supplies a fabricated ready state or replaces the tested touch RPMh path.
 * Real final-series headers check each signature when this file is compiled.
 */
#include <stdio.h>
#include <stdlib.h>
#include "venus_rpmh_test_shim.h"
#include <dev/venus_gpu/venus_gmu_transport_internal.h>
#include <dev/venus_gpu/venus_gmu_bootstrap_internal.h>
#include <dev/venus_gpu/venus_gmu_dependencies.h>
#include <dev/venus_gpu/venus_sha256.h>
#include <dev/venus_gpu_votes/venus_gmu_votes.h>

static _Noreturn void unexpected_gmu_call(const char *name)
{
    fprintf(stderr, "touch-only RPMh suite unexpectedly reached GMU dependency: %s\n", name);
    abort();
}

#define UNUSED __attribute__((unused))
#define GMU_STUB(result, name, parameters) \
    result name parameters { unexpected_gmu_call(#name); }

GMU_STUB(uintptr_t, venus_rpmh_test_current_thread, (void))
GMU_STUB(void, absolutetime_to_nanoseconds, (uint64_t value UNUSED, uint64_t *out UNUSED))
GMU_STUB(vm_offset_t, ml_io_map_with_prot,
    (vm_offset_t address UNUSED, vm_size_t size UNUSED, vm_prot_t prot UNUSED))
GMU_STUB(enum vg2_result, v163_fail,
    (struct v163_engine *engine UNUSED, enum vg2_result result UNUSED))
GMU_STUB(enum vg2_result, v163_qmp_open_impl,
    (struct v163_engine *engine UNUSED, const void *scope UNUSED, uint64_t end UNUSED))
GMU_STUB(enum vg2_result, v163_qmp_submit_impl,
    (struct v163_engine *engine UNUSED, const void *scope UNUSED,
     const struct v161_packet *packet UNUSED, uint64_t *cookie UNUSED, uint64_t end UNUSED))
GMU_STUB(enum vg2_result, v163_qmp_poll_impl,
    (struct v163_engine *engine UNUSED, const void *scope UNUSED, uint64_t cookie UNUSED,
     struct v161_delivery *delivery UNUSED, uint64_t end UNUSED))
GMU_STUB(enum vg2_result, v163_rsc_submit_impl,
    (struct v163_engine *engine UNUSED, const void *scope UNUSED, bool ddr UNUSED,
     uint64_t *cookie UNUSED, uint64_t end UNUSED))
GMU_STUB(enum vg2_result, v163_rsc_poll_impl,
    (struct v163_engine *engine UNUSED, const void *scope UNUSED, bool ddr UNUSED,
     uint64_t cookie UNUSED, struct v161_delivery *delivery UNUSED, uint64_t end UNUSED))
GMU_STUB(enum vg2_result, v167_rsc_submit_impl,
    (struct v163_engine *engine UNUSED, const void *scope UNUSED, enum v167_target target UNUSED,
     uint64_t *cookie UNUSED, uint64_t end UNUSED))
GMU_STUB(enum vg2_result, v167_rsc_poll_impl,
    (struct v163_engine *engine UNUSED, const void *scope UNUSED, enum v167_target target UNUSED,
     uint64_t cookie UNUSED, struct v161_delivery *delivery UNUSED, uint64_t end UNUSED))
GMU_STUB(enum vg2_result, v164_arc_from_resource,
    (const struct vgr_resource *resource UNUSED, struct v164_arc_table *table UNUSED))
GMU_STUB(enum vg2_result, v164_mxc_decode,
    (const uint8_t *data UNUSED, size_t size UNUSED, struct v164_arc_table *table UNUSED))
GMU_STUB(enum vg2_result, v164_aggregate,
    (const struct v164_arc_table tables[V164_RAILS] UNUSED,
     const struct v164_client *clients UNUSED, size_t count UNUSED,
     struct v164_aggregate *aggregate UNUSED))
GMU_STUB(enum vg2_result, v164_pll_decode,
    (const struct v164_pll_raw *raw UNUSED, uint32_t xo UNUSED,
     struct v164_pll_decoded *decoded UNUSED))
GMU_STUB(bool, v164_pll_stable,
    (const struct v164_pll_raw *first UNUSED, const struct v164_pll_raw *second UNUSED))
GMU_STUB(enum vg2_result, v164_observation_query,
    (const struct v164_ref *ref UNUSED, const struct v163_scope *scope UNUSED,
     const struct v161_session *session UNUSED, const struct v161_identity *identity UNUSED,
     const struct vgr_live_ref *source UNUSED, struct v164_observation *observation UNUSED,
     uint64_t end UNUSED))
GMU_STUB(const struct vgv_profile *, venus_gmu_votes_native_profile, (void))
GMU_STUB(enum vgv_result, venus_gmu_votes_build,
    (const struct vgv_input *input UNUSED, struct vgv_plan *plan UNUSED, struct vgv_error *error UNUSED))
GMU_STUB(enum vgv_result, venus_gmu_bcm_ib_votes,
    (const struct vgv_bcm *bcms UNUSED, size_t count UNUSED, uint32_t ib UNUSED,
     uint32_t *data UNUSED, uint32_t *wait_mask UNUSED))
GMU_STUB(enum vgr_result, venus_gpu_resources_live_view,
    (const struct vgr_live_ref *ref UNUSED, const struct vgr_report **report UNUSED,
     const uint8_t **snapshot UNUSED, size_t *bytes UNUSED))
GMU_STUB(bool, vg2_sha256,
    (const uint8_t *data UNUSED, size_t bytes UNUSED, uint8_t digest[32] UNUSED))

#undef GMU_STUB
#undef UNUSED
