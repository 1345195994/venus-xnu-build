#include "venus_gmu_startup_votes.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct fake {
	uint64_t clock;
	uint32_t host[VG1_VOTE_MAX_STALE_ACKS + 1u][VGV_PACKET_WORDS];
	size_t host_words[VG1_VOTE_MAX_STALE_ACKS + 1u];
	uint32_t sent, doorbells, stale_before_good;
	bool ack_ready, faults_ok;
	enum vg2_result enqueue_result, doorbell_result, dequeue_result;
	uint32_t remote_status;
	uint32_t ack_id, ack_words, ack_payload;
};

static bool tick(void *context, uint64_t *out)
{
	struct fake *f = context;
	f->clock++;
	*out = f->clock;
	return true;
}

static enum vg2_result enqueue(void *context, const uint32_t *packet, size_t words)
{
	struct fake *f = context;
	if (f->enqueue_result != VG2_OK) return f->enqueue_result;
	assert(f->sent < VG1_VOTE_MAX_STALE_ACKS + 1u);
	assert(words <= VGV_PACKET_WORDS);
	memcpy(f->host[f->sent], packet, words * sizeof(*packet));
	f->host_words[f->sent++] = words;
	return VG2_OK;
}

static enum vg2_result doorbell(void *context)
{
	struct fake *f = context;
	++f->doorbells;
	if (f->doorbell_result != VG2_OK) return f->doorbell_result;
	f->ack_ready = true;
	return VG2_OK;
}

static enum vg2_result dequeue(void *context, uint32_t queue, uint32_t *packet,
	size_t capacity, size_t *words)
{
	struct fake *f = context;
	assert(queue == 1u);
	(void)capacity;
	if (f->dequeue_result != VG2_OK) return f->dequeue_result;
	if (!f->ack_ready) return VG2_EMPTY;
	assert(f->sent > 0u);
	const uint32_t *host = f->host[f->sent - 1u];
	if (f->stale_before_good) {
		--f->stale_before_good;
		packet[0] = 1u | (4u << 8) | (VG2_HFI_ACK_TYPE << 16);
		packet[1] = host[0] ^ (1u << 20);
		packet[2] = 0;
		packet[3] = 1;
		*words = 4;
		return VG2_OK;
	}
	uint32_t id = f->ack_id ? f->ack_id : 1u;
	uint32_t n = f->ack_words ? f->ack_words : 4u;
	packet[0] = id | (n << 8) | (VG2_HFI_ACK_TYPE << 16);
	packet[1] = host[0];
	packet[2] = f->remote_status;
	if (n >= 4u) packet[3] = f->ack_words ? f->ack_payload : 1u;
	*words = n;
	f->ack_ready = false;
	return VG2_OK;
}

static bool faults_unchanged(void *context)
{
	return ((struct fake *)context)->faults_ok;
}

static struct vgv_plan plan(void)
{
	static const uint32_t ids[VGV_PACKET_COUNT] = {4u, 3u, 7u, 11u, 14u, 30u, 30u};
	static const uint32_t counts[VGV_PACKET_COUNT] = {VGV_PERF_WORDS, VGV_BW_WORDS,
		VGV_ACD_WORDS, 4u, 2u, 4u, 4u};
	struct vgv_plan p = {0};
	p.packet_count = VGV_PACKET_COUNT;
	for (unsigned i = 0; i < VGV_PACKET_COUNT; ++i) {
		p.packets[i].word_count = counts[i];
		p.packets[i].words[0] = ids[i] | (counts[i] << 8);
	}
	return p;
}

static struct vg1_vote_io io(struct fake *f)
{
	return (struct vg1_vote_io){
		.context = f, .enqueue = enqueue, .doorbell = doorbell, .dequeue = dequeue,
		.faults_unchanged = faults_unchanged, .monotonic_us = tick
	};
}

static void complete_session(void)
{
	struct fake f = {.faults_ok = true};
	struct vgv_plan p = plan();
	struct vg1_vote_session s = {0};
	struct vg1_vote_io callbacks = io(&f);
	assert(vg1_vote_bind(&s, true, &p, &callbacks, 1u, 100u) == VG1_OK);
	for (unsigned i = 0; i < 64u && s.state != VG1_VOTE_DONE; ++i)
		assert(vg1_vote_step(&s) == VG1_AGAIN || s.state == VG1_VOTE_DONE);
	assert(s.state == VG1_VOTE_DONE && s.sent_packets == VGV_PACKET_COUNT);
	assert(s.acked_packets == VGV_PACKET_COUNT && s.sequence.next == 8u);
	assert(f.doorbells == VGV_PACKET_COUNT);
}

static void stale_ack_then_recover(void)
{
	struct fake f = {.faults_ok = true, .stale_before_good = 2u};
	struct vgv_plan p = plan();
	struct vg1_vote_session s = {0};
	struct vg1_vote_io callbacks = io(&f);
	assert(vg1_vote_bind(&s, true, &p, &callbacks, 9u, 100u) == VG1_OK);
	assert(vg1_vote_step(&s) == VG1_AGAIN);
	assert(vg1_vote_step(&s) == VG1_AGAIN);
	assert(vg1_vote_step(&s) == VG1_AGAIN);
	assert(s.state == VG1_VOTE_WAIT_ACK && s.stale_acks == 2u);
}

static void terminal_failures(void)
{
	struct vgv_plan p = plan();
	struct fake f = {.faults_ok = true, .enqueue_result = VG2_IO};
	struct vg1_vote_session s = {0};
	struct vg1_vote_io callbacks = io(&f);
	assert(vg1_vote_bind(&s, true, &p, &callbacks, 20u, 100u) == VG1_OK);
	assert(vg1_vote_step(&s) == VG1_IO && s.state == VG1_VOTE_FAILED && s.sequence.next == 21u);

	f = (struct fake){.faults_ok = true, .doorbell_result = VG2_IO};
	s = (struct vg1_vote_session){0}; callbacks = io(&f);
	assert(vg1_vote_bind(&s, true, &p, &callbacks, 30u, 100u) == VG1_OK);
	assert(vg1_vote_step(&s) == VG1_IO && s.state == VG1_VOTE_FAILED && s.sequence.next == 31u);

	f = (struct fake){.faults_ok = true, .remote_status = 1u};
	s = (struct vg1_vote_session){0}; callbacks = io(&f);
	assert(vg1_vote_bind(&s, true, &p, &callbacks, 40u, 100u) == VG1_OK);
	assert(vg1_vote_step(&s) == VG1_AGAIN);
	assert(vg1_vote_step(&s) == VG1_REMOTE_ERROR && s.state == VG1_VOTE_FAILED);

	f = (struct fake){.faults_ok = false};
	s = (struct vg1_vote_session){0}; callbacks = io(&f);
	assert(vg1_vote_bind(&s, true, &p, &callbacks, 50u, 100u) == VG1_OK);
	assert(vg1_vote_step(&s) == VG1_POLICY && s.state == VG1_VOTE_FAILED);
}

int main(void)
{
	struct fake f = {.faults_ok = true};
	struct vg1_vote_session disabled = {0};
	struct vgv_plan p = plan();
	struct vg1_vote_io callbacks = io(&f);
	assert(vg1_vote_bind(&disabled, false, &p, &callbacks, 1u, 100u) == VG1_OK);
	assert(disabled.state == VG1_VOTE_OFF && vg1_vote_step(&disabled) == VG1_OK);
	complete_session();
	{
		/* Real A660 HFI_F2H_MSG_ACK (id=126) 3-word and 4-word zero-payload ACKs */
		struct vgv_plan p2 = plan();
		for (uint32_t nw = 3u; nw <= 4u; ++nw) {
			struct fake f2 = {.faults_ok = true, .ack_id = 126u, .ack_words = nw, .ack_payload = 0u};
			struct vg1_vote_session s2 = {0};
			struct vg1_vote_io cb2 = io(&f2);
			assert(vg1_vote_bind(&s2, true, &p2, &cb2, 1u, 100u) == VG1_OK);
			for (unsigned i = 0; i < 64u && s2.state != VG1_VOTE_DONE; ++i)
				assert(vg1_vote_step(&s2) == VG1_AGAIN || s2.state == VG1_VOTE_DONE);
			assert(s2.state == VG1_VOTE_DONE && s2.acked_packets == VGV_PACKET_COUNT);
		}
	}
	stale_ack_then_recover();
	terminal_failures();
	puts("PASS Venus G1 startup votes: 7 ordered packets, ACK sequencing, stale ACK tolerance, terminal unknown-result stops");
	return 0;
}
