/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "aaudio-ring.h"

static int round_up_power_of_two(uint64_t value, uint32_t *result)
{
	uint32_t rounded = 1;

	if (value == 0 || value > UINT32_MAX)
		return -EOVERFLOW;
	while (rounded < value) {
		if (rounded > UINT32_MAX / 2u)
			return -EOVERFLOW;
		rounded <<= 1;
	}
	*result = rounded;
	return 0;
}

int aaudio_ring_init(struct aaudio_ring *ring,
		uint32_t frame_size, uint32_t minimum_capacity_frames)
{
	uint64_t minimum_bytes;
	uint32_t size_bytes;
	int res;

	if (ring == NULL || frame_size == 0 || minimum_capacity_frames == 0)
		return -EINVAL;
	minimum_bytes = (uint64_t)frame_size * minimum_capacity_frames;
	if ((res = round_up_power_of_two(minimum_bytes, &size_bytes)) < 0)
		return res;

	memset(ring, 0, sizeof(*ring));
	ring->data = calloc(1, size_bytes);
	if (ring->data == NULL)
		return -ENOMEM;
	ring->size_bytes = size_bytes;
	ring->frame_size = frame_size;
	ring->capacity_frames = size_bytes / frame_size;
	spa_ringbuffer_init(&ring->state);
	return 0;
}

void aaudio_ring_clear(struct aaudio_ring *ring)
{
	if (ring == NULL)
		return;
	free(ring->data);
	memset(ring, 0, sizeof(*ring));
}

void aaudio_ring_reset(struct aaudio_ring *ring)
{
	if (ring == NULL)
		return;
	spa_ringbuffer_init(&ring->state);
}

uint32_t aaudio_ring_fill_frames(struct aaudio_ring *ring)
{
	uint32_t index;
	int32_t fill;

	if (ring == NULL || ring->data == NULL || ring->frame_size == 0)
		return 0;
	fill = spa_ringbuffer_get_read_index(&ring->state, &index);
	if (fill < 0 || (uint32_t)fill > ring->size_bytes)
		return 0;
	return (uint32_t)fill / ring->frame_size;
}

uint32_t aaudio_ring_free_frames(struct aaudio_ring *ring)
{
	uint32_t index;
	int32_t fill;

	if (ring == NULL || ring->data == NULL || ring->frame_size == 0)
		return 0;
	fill = spa_ringbuffer_get_write_index(&ring->state, &index);
	if (fill < 0 || (uint32_t)fill > ring->size_bytes)
		return 0;
	return (ring->size_bytes - (uint32_t)fill) / ring->frame_size;
}

uint32_t aaudio_ring_write_frames(struct aaudio_ring *ring,
		const void *source, uint32_t frames)
{
	uint32_t index;
	uint32_t writable;
	uint32_t bytes;
	int32_t fill;

	if (ring == NULL || ring->data == NULL || source == NULL ||
			ring->frame_size == 0 || frames == 0)
		return 0;
	fill = spa_ringbuffer_get_write_index(&ring->state, &index);
	if (fill < 0 || (uint32_t)fill > ring->size_bytes)
		return 0;
	writable = (ring->size_bytes - (uint32_t)fill) / ring->frame_size;
	writable = SPA_MIN(writable, frames);
	bytes = writable * ring->frame_size;
	spa_ringbuffer_write_data(&ring->state, ring->data, ring->size_bytes,
			index & (ring->size_bytes - 1u), source, bytes);
	spa_ringbuffer_write_update(&ring->state, index + bytes);
	return writable;
}

uint32_t aaudio_ring_read_frames(struct aaudio_ring *ring,
		void *destination, uint32_t frames)
{
	uint32_t index;
	uint32_t readable;
	uint32_t bytes;
	int32_t fill;

	if (ring == NULL || ring->data == NULL || destination == NULL ||
			ring->frame_size == 0 || frames == 0)
		return 0;
	fill = spa_ringbuffer_get_read_index(&ring->state, &index);
	if (fill < 0 || (uint32_t)fill > ring->size_bytes)
		return 0;
	readable = (uint32_t)fill / ring->frame_size;
	readable = SPA_MIN(readable, frames);
	bytes = readable * ring->frame_size;
	spa_ringbuffer_read_data(&ring->state, ring->data, ring->size_bytes,
			index & (ring->size_bytes - 1u), destination, bytes);
	spa_ringbuffer_read_update(&ring->state, index + bytes);
	return readable;
}
