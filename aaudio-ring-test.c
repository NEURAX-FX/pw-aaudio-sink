/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <spa/utils/defs.h>

#include "aaudio-ring.h"

#define STRESS_VALUES 200000u

struct stress_context {
	struct aaudio_ring ring;
};

static void test_prefill_uses_callback_and_graph_block(void)
{
	assert(aaudio_ring_prefill_target(8196, 4096, 131072, 32768) == 16388);
	assert(aaudio_ring_prefill_target(24588, 4096, 131072, 32768) == 32780);
	assert(aaudio_ring_prefill_target(8196, 1024, 131072, 32768) == 10244);
}

static void test_prefill_leaves_space_for_whole_block(void)
{
	struct aaudio_ring ring;
	uint8_t block[15] = { 0 };
	uint32_t target;

	assert(aaudio_ring_init(&ring, 1, 32) == 0);
	target = aaudio_ring_prefill_target(UINT32_MAX, 15, ring.capacity_frames, 15);
	assert(aaudio_ring_write_frames(&ring, block, 15) == 15);
	assert(aaudio_ring_fill_frames(&ring) < target);
	assert(aaudio_ring_write_frames(&ring, block, 15) == 15);
	assert(aaudio_ring_fill_frames(&ring) >= target);
	aaudio_ring_clear(&ring);
}

static void test_rejects_invalid_sizes(void)
{
	struct aaudio_ring ring;

	assert(aaudio_ring_init(&ring, 0, 8) == -EINVAL);
	assert(aaudio_ring_init(&ring, 4, 0) == -EINVAL);
	assert(aaudio_ring_init(&ring, UINT32_MAX, 2) == -EOVERFLOW);
}

static void test_rounds_capacity_and_preserves_frames(void)
{
	struct aaudio_ring ring;
	uint32_t input[12];
	uint32_t output[12] = { 0 };
	uint32_t i;

	for (i = 0; i < SPA_N_ELEMENTS(input); i++)
		input[i] = i + 1;
	assert(aaudio_ring_init(&ring, sizeof(uint32_t), 10) == 0);
	assert(ring.capacity_frames >= 10);
	assert((ring.size_bytes & (ring.size_bytes - 1)) == 0);
	assert(aaudio_ring_write_frames(&ring, input, 10) == 10);
	assert(aaudio_ring_read_frames(&ring, output, 6) == 6);
	assert(aaudio_ring_write_frames(&ring, &input[10], 2) == 2);
	assert(aaudio_ring_read_frames(&ring, &output[6], 6) == 6);
	assert(memcmp(input, output, sizeof(input)) == 0);
	aaudio_ring_clear(&ring);
}

static void test_bounds_partial_read_and_write(void)
{
	struct aaudio_ring ring;
	uint16_t input[32] = { 0 };
	uint16_t output[32] = { 0 };
	uint32_t capacity;

	assert(aaudio_ring_init(&ring, sizeof(uint16_t), 8) == 0);
	capacity = ring.capacity_frames;
	assert(aaudio_ring_write_frames(&ring, input, capacity + 4) == capacity);
	assert(aaudio_ring_free_frames(&ring) == 0);
	assert(aaudio_ring_read_frames(&ring, output, capacity + 4) == capacity);
	assert(aaudio_ring_fill_frames(&ring) == 0);
	aaudio_ring_clear(&ring);
}

static void test_reset_discards_buffered_frames(void)
{
	struct aaudio_ring ring;
	uint32_t value = 7;

	assert(aaudio_ring_init(&ring, sizeof(value), 8) == 0);
	assert(aaudio_ring_write_frames(&ring, &value, 1) == 1);
	aaudio_ring_reset(&ring);
	assert(aaudio_ring_fill_frames(&ring) == 0);
	assert(aaudio_ring_free_frames(&ring) == ring.capacity_frames);
	aaudio_ring_clear(&ring);
}

static void *stress_writer(void *userdata)
{
	struct stress_context *context = userdata;
	uint32_t values[17];
	uint32_t written = 0;

	while (written < STRESS_VALUES) {
		uint32_t batch = SPA_MIN(17u, STRESS_VALUES - written);
		uint32_t i;
		uint32_t count;

		for (i = 0; i < batch; i++)
			values[i] = written + i + 1;
		count = aaudio_ring_write_frames(&context->ring, values, batch);
		if (count == 0)
			sched_yield();
		written += count;
	}
	return NULL;
}

static void test_threaded_spsc_ordering(void)
{
	struct stress_context context;
	uint32_t values[13];
	uint32_t consumed = 0;
	pthread_t writer;

	assert(aaudio_ring_init(&context.ring, sizeof(uint32_t), 64) == 0);
	assert(pthread_create(&writer, NULL, stress_writer, &context) == 0);
	while (consumed < STRESS_VALUES) {
		uint32_t batch = SPA_MIN(13u, STRESS_VALUES - consumed);
		uint32_t count = aaudio_ring_read_frames(&context.ring,
				values, batch);
		uint32_t i;

		if (count == 0) {
			sched_yield();
			continue;
		}
		for (i = 0; i < count; i++)
			assert(values[i] == consumed + i + 1);
		consumed += count;
	}
	assert(pthread_join(writer, NULL) == 0);
	aaudio_ring_clear(&context.ring);
}

int main(void)
{
	test_prefill_uses_callback_and_graph_block();
	test_prefill_leaves_space_for_whole_block();
	test_rejects_invalid_sizes();
	test_rounds_capacity_and_preserves_frames();
	test_bounds_partial_read_and_write();
	test_reset_discards_buffered_frames();
	test_threaded_spsc_ordering();
	puts("aaudio-ring-test: PASS");
	return 0;
}
