/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef AAUDIO_RING_H
#define AAUDIO_RING_H

#include <stdint.h>

#include <spa/utils/ringbuffer.h>

struct aaudio_ring {
	struct spa_ringbuffer state;
	uint8_t *data;
	uint32_t size_bytes;
	uint32_t frame_size;
	uint32_t capacity_frames;
};

int aaudio_ring_init(struct aaudio_ring *ring,
		uint32_t frame_size, uint32_t minimum_capacity_frames);
void aaudio_ring_clear(struct aaudio_ring *ring);
void aaudio_ring_reset(struct aaudio_ring *ring);
uint32_t aaudio_ring_fill_frames(struct aaudio_ring *ring);
uint32_t aaudio_ring_free_frames(struct aaudio_ring *ring);
uint32_t aaudio_ring_write_frames(struct aaudio_ring *ring,
		const void *source, uint32_t frames);
uint32_t aaudio_ring_read_frames(struct aaudio_ring *ring,
		void *destination, uint32_t frames);

#define AAUDIO_RING_PREFILL_QUANTA 2u

static inline uint32_t aaudio_ring_prefill_target(uint32_t callback_frames,
		uint32_t quantum_frames, uint32_t capacity_frames,
		uint32_t max_block_frames)
{
	uint64_t target = callback_frames +
			(uint64_t)AAUDIO_RING_PREFILL_QUANTA * quantum_frames;

	/* Leave room for a whole graph block to cross the prefill threshold. */
	return (uint32_t)SPA_MIN(target, capacity_frames - max_block_frames);
}

#endif
