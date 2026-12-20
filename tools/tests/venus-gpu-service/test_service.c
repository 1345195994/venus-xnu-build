#include "venus_gpu_service.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const struct venus_range gmu_vma[4] = {
    { 0x00000000u, 0x00004000u },
    { 0x00004000u, 0x00ffc000u },
    { 0x10004000u, 0x00004000u },
    { 0x60000000u, 0x20000000u }
};

static struct v173_snapshot good_snapshot(void)
{
    return (struct v173_snapshot){
        .stage = V173_EXPECTED_STAGE,
        .power_state = V173_EXPECTED_POWER_STATE,
        .p2_state = V173_EXPECTED_P2_STATE,
        .sampled_at_us = 2000,
        .ownership_epoch = 77,
        .run_nonce = 77,
        .post_sampled_at_us = 1900,
        .dt_source_chipid = 0x06060001u,
        .confirmed_reset = 0,
        .ack_version = V173_EXPECTED_ACK,
        .mappings_retained = true,
        .firmware_init_observed = true,
        .fresh_version_ack = true
    };
}

static struct v173_profile build_profile(void)
{
    struct v173_profile p;
    struct v173_snapshot s = good_snapshot();
    assert(v173_profile_build(&s, &venus_a660_expected, gmu_vma, &p) == V173_OK);
    assert(p.abi_version == V173_ABI_VERSION);
    assert(p.gpu_id == 660u && p.chip_id == 0x06060001u);
    assert(p.gmem_size == 0x180000u && p.ubwc_mode == 4u && p.highest_bank_bit == 16u);
    assert(p.pas_id == 13u && p.gmu_stream_id == 5u && p.gmu_stream_mask == 0x400u);
    assert(p.framebuffer_width == 1440u && p.framebuffer_height == 3200u);
    assert(p.ack_authenticated && p.mmio_allowed && p.cp_microprobe_allowed);
    assert(!p.renderer_allowed && !(p.feature_mask & (V173_FEATURE_MESA_BRIDGE | V173_FEATURE_TURNIP)));
    assert(p.fingerprint != 0);
    return p;
}

static void expect_rejected(struct v173_snapshot s, enum v173_result expected)
{
    struct v173_profile p;
    memset(&p, 0xa5, sizeof(p));
    assert(v173_profile_build(&s, &venus_a660_expected, gmu_vma, &p) == expected);
    const unsigned char *b = (const unsigned char *)&p;
    for (size_t i = 0; i < sizeof(p); ++i) assert(b[i] == 0);
}

int main(void)
{
    struct v173_profile p = build_profile();
    struct v173_snapshot s = good_snapshot();

    s.stage = 10; expect_rejected(s, V173_INCOMPLETE); s = good_snapshot();
    s.power_state = 11; expect_rejected(s, V173_INCOMPLETE); s = good_snapshot();
    s.p2_state = 12; expect_rejected(s, V173_INCOMPLETE); s = good_snapshot();
    s.mappings_retained = false; expect_rejected(s, V173_INCOMPLETE); s = good_snapshot();
    s.firmware_init_observed = false; expect_rejected(s, V173_INCOMPLETE); s = good_snapshot();
    s.fresh_version_ack = false; expect_rejected(s, V173_INCOMPLETE); s = good_snapshot();
    s.confirmed_reset = 1; expect_rejected(s, V173_INCOMPLETE); s = good_snapshot();
    s.dt_source_chipid = 0x06050002u; expect_rejected(s, V173_MISMATCH); s = good_snapshot();
    s.ack_version = 0x30010007u; expect_rejected(s, V173_STALE); s = good_snapshot();
    s.ownership_epoch = 78; expect_rejected(s, V173_STALE); s = good_snapshot();
    s.run_nonce = 0; expect_rejected(s, V173_STALE); s = good_snapshot();

    struct venus_range overlap[V173_GMU_VMA_COUNT];
    memcpy(overlap, gmu_vma, sizeof(overlap)); overlap[3].base = 0x10000000u;
    struct v173_profile rejected;
    assert(v173_profile_build(&s, &venus_a660_expected, overlap, &rejected) == V173_RANGE);
    assert(v173_profile_build(&s, &venus_a660_expected, gmu_vma, NULL) == V173_ARGUMENT);

    struct v173_buffer command = {
        .iova = 0x60004000u, .bytes = 0x1000u,
        .flags = V173_BUFFER_UNCACHED_SHARED, .handle = 1u, .owner_epoch = 77u
    };
    struct v173_buffer fence = {
        .iova = 0x60008000u, .bytes = 0x1000u,
        .flags = V173_BUFFER_UNCACHED_SHARED, .handle = 2u, .owner_epoch = 77u
    };
    assert(v173_buffer_validate(&p, &command, V173_BUFFER_COMMAND) == V173_OK);
    assert(v173_buffer_validate(&p, &fence, V173_BUFFER_FENCE) == V173_OK);
    struct v173_submission sub = {
        .command = command, .fence = fence, .command_bytes = 16u,
        .fence_value = 1u, .queue_id = 0u, .owner_epoch = 77u
    };
    assert(v173_submission_validate(&p, &sub) == V173_OK);

    command.iova |= 4u; assert(v173_buffer_validate(&p, &command, V173_BUFFER_COMMAND) == V173_ALIGNMENT);
    command.iova = 0x60004000u; command.bytes = 0x11000u;
    assert(v173_buffer_validate(&p, &command, V173_BUFFER_COMMAND) == V173_RANGE);
    command.bytes = 0x1000u; command.flags = 0;
    assert(v173_buffer_validate(&p, &command, V173_BUFFER_COMMAND) == V173_POLICY);
    command.flags = V173_BUFFER_UNCACHED_SHARED; command.iova = fence.iova;
    sub.command = command; assert(v173_submission_validate(&p, &sub) == V173_OVERLAP);
    sub.command = (struct v173_buffer){
        .iova = 0x60004000u, .bytes = 0x1000u,
        .flags = V173_BUFFER_UNCACHED_SHARED, .handle = 1u, .owner_epoch = 77u
    };
    sub.command_bytes = 2u; assert(v173_submission_validate(&p, &sub) == V173_POLICY);
    sub.command_bytes = 16u; sub.fence_value = 0;
    assert(v173_submission_validate(&p, &sub) == V173_POLICY);

    command.owner_epoch = 76u;
    assert(v173_buffer_validate(&p, &command, V173_BUFFER_COMMAND) == V173_STALE);
    command.owner_epoch = 77u; command.handle = 0u;
    assert(v173_buffer_validate(&p, &command, V173_BUFFER_COMMAND) == V173_POLICY);
    command.handle = 1u; sub.command = command; sub.owner_epoch = 76u;
    assert(v173_submission_validate(&p, &sub) == V173_STALE);
    sub.owner_epoch = 77u; sub.queue_id = 1u;
    assert(v173_submission_validate(&p, &sub) == V173_POLICY);
    sub.queue_id = 0u; sub.command.handle = sub.fence.handle;
    assert(v173_submission_validate(&p, &sub) == V173_POLICY);

    struct v173_snapshot other = good_snapshot(); other.run_nonce++;
    struct v173_profile p2;
    /* The identity mismatch is rejected, and a valid new epoch changes the
     * replay fingerprint rather than silently reusing the old one. */
    other.ownership_epoch = other.run_nonce;
    assert(v173_profile_build(&other, &venus_a660_expected, gmu_vma, &p2) == V173_OK);
    assert(p2.fingerprint != p.fingerprint);

    printf("PASS Venus 0172/0173 capability broker: gates=11 buffers=16 ownership=epoch fingerprint=%016llx renderer=0\n",
        (unsigned long long)p.fingerprint);
    return 0;
}
