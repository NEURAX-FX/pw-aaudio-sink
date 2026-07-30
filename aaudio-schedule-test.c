/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "aaudio-schedule.h"

static void test_first_tick_is_immediate(void)
{
	struct aaudio_schedule schedule = { 0 };
	struct aaudio_schedule_result result;

	assert(aaudio_schedule_start(&schedule, UINT64_C(1000000000),
			1024, 48000) == 0);
	assert(aaudio_schedule_tick(&schedule, UINT64_C(1000000000),
			1024, 48000, &result) == 0);
	assert(result.nsec == UINT64_C(1000000000));
	assert(result.next_nsec == UINT64_C(1021333333));
	assert(result.elapsed_cycles == 1);
	assert(result.skipped_cycles == 0);
}

static void test_fractional_period_has_no_drift(void)
{
	struct aaudio_schedule schedule = { 0 };
	struct aaudio_schedule_result result = { 0 };
	uint32_t i;

	assert(aaudio_schedule_start(&schedule, UINT64_C(1000000000),
			1024, 48000) == 0);
	for (i = 0; i < 375; i++) {
		uint64_t now = i == 0 ? UINT64_C(1000000000) :
			result.next_nsec;

		assert(aaudio_schedule_tick(&schedule, now,
				1024, 48000, &result) == 0);
	}
	assert(result.next_nsec == UINT64_C(9000000000));
}

static void test_late_tick_skips_without_burst(void)
{
	struct aaudio_schedule schedule = { 0 };
	struct aaudio_schedule_result result;

	assert(aaudio_schedule_start(&schedule, UINT64_C(1000000000),
			100, 1000) == 0);
	assert(aaudio_schedule_tick(&schedule, UINT64_C(1350000000),
			100, 1000, &result) == 0);
	assert(result.nsec == UINT64_C(1300000000));
	assert(result.next_nsec == UINT64_C(1400000000));
	assert(result.elapsed_cycles == 4);
	assert(result.skipped_cycles == 3);
}

static void test_reconfigures_at_armed_deadline(void)
{
	struct aaudio_schedule schedule = { 0 };
	struct aaudio_schedule_result result;

	assert(aaudio_schedule_start(&schedule, UINT64_C(1000000000),
			1024, 48000) == 0);
	assert(aaudio_schedule_tick(&schedule, UINT64_C(1000000000),
			1024, 48000, &result) == 0);
	assert(result.next_nsec == UINT64_C(1021333333));
	assert(aaudio_schedule_tick(&schedule, result.next_nsec,
			960, 48000, &result) == 0);
	assert(result.nsec == UINT64_C(1021333333));
	assert(result.next_nsec == UINT64_C(1041333333));
	assert(result.elapsed_cycles == 1);
	assert(result.skipped_cycles == 0);
}

static void test_rejects_invalid_inputs_without_advancing(void)
{
	struct aaudio_schedule schedule = { 0 };
	struct aaudio_schedule snapshot;
	struct aaudio_schedule_result result;

	assert(aaudio_schedule_start(NULL, 0, 1, 1) == -EINVAL);
	assert(aaudio_schedule_start(&schedule, 0, 0, 48000) == -EINVAL);
	assert(aaudio_schedule_start(&schedule, 0, 1, 0) == -EINVAL);
	assert(aaudio_schedule_start(&schedule, 0, 1, 2000000000u) ==
			-EINVAL);

	assert(aaudio_schedule_start(&schedule, UINT64_C(1000000000),
			1024, 48000) == 0);
	snapshot = schedule;
	assert(aaudio_schedule_tick(&schedule, UINT64_C(999999999),
			1024, 48000, &result) == -EAGAIN);
	assert(memcmp(&schedule, &snapshot, sizeof(schedule)) == 0);
	assert(aaudio_schedule_tick(&schedule, UINT64_C(1000000000),
			1024, 48000, NULL) == -EINVAL);
	assert(memcmp(&schedule, &snapshot, sizeof(schedule)) == 0);

	aaudio_schedule_stop(&schedule);
	assert(aaudio_schedule_tick(&schedule, UINT64_C(1000000000),
			1024, 48000, &result) == -EPIPE);
}

static void test_rejects_deadline_overflow(void)
{
	struct aaudio_schedule schedule = { 0 };
	struct aaudio_schedule snapshot;
	struct aaudio_schedule_result result;

	assert(aaudio_schedule_start(&schedule, UINT64_MAX - 5,
			100, 1000) == 0);
	snapshot = schedule;
	assert(aaudio_schedule_tick(&schedule, UINT64_MAX - 5,
			100, 1000, &result) == -ERANGE);
	assert(memcmp(&schedule, &snapshot, sizeof(schedule)) == 0);
}

int main(void)
{
	test_first_tick_is_immediate();
	test_fractional_period_has_no_drift();
	test_late_tick_skips_without_burst();
	test_reconfigures_at_armed_deadline();
	test_rejects_invalid_inputs_without_advancing();
	test_rejects_deadline_overflow();
	puts("aaudio-schedule-test: PASS");
	return 0;
}
