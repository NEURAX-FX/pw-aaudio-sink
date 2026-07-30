/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef AAUDIO_SCHEDULE_H
#define AAUDIO_SCHEDULE_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#define AAUDIO_NSEC_PER_SEC UINT64_C(1000000000)

struct aaudio_schedule {
	uint64_t epoch_nsec;
	uint64_t next_cycle;
	uint32_t duration;
	uint32_t rate;
	bool active;
};

struct aaudio_schedule_result {
	uint64_t nsec;
	uint64_t next_nsec;
	uint64_t elapsed_cycles;
	uint64_t skipped_cycles;
};

static inline int aaudio_schedule_validate(uint32_t duration, uint32_t rate)
{
	__uint128_t period_numerator;

	if (duration == 0 || rate == 0)
		return -EINVAL;
	period_numerator = (__uint128_t)duration * AAUDIO_NSEC_PER_SEC;
	if (period_numerator < rate)
		return -EINVAL;
	return 0;
}

static inline int aaudio_schedule_deadline(const struct aaudio_schedule *state,
		uint64_t cycle, uint64_t *deadline)
{
	__uint128_t offset;

	if (state == NULL || deadline == NULL)
		return -EINVAL;
	offset = (__uint128_t)cycle * state->duration * AAUDIO_NSEC_PER_SEC;
	offset /= state->rate;
	if (offset > UINT64_MAX || state->epoch_nsec > UINT64_MAX - (uint64_t)offset)
		return -ERANGE;
	*deadline = state->epoch_nsec + (uint64_t)offset;
	return 0;
}

static inline int aaudio_schedule_start(struct aaudio_schedule *state,
		uint64_t now, uint32_t duration, uint32_t rate)
{
	struct aaudio_schedule next;
	int res;

	if (state == NULL)
		return -EINVAL;
	if ((res = aaudio_schedule_validate(duration, rate)) < 0)
		return res;
	next = (struct aaudio_schedule) {
		.epoch_nsec = now,
		.duration = duration,
		.rate = rate,
		.active = true,
	};
	*state = next;
	return 0;
}

static inline void aaudio_schedule_stop(struct aaudio_schedule *state)
{
	if (state != NULL)
		*state = (struct aaudio_schedule) { 0 };
}

static inline int aaudio_schedule_tick(struct aaudio_schedule *state,
		uint64_t now, uint32_t duration, uint32_t rate,
		struct aaudio_schedule_result *result)
{
	struct aaudio_schedule next;
	struct aaudio_schedule_result output;
	__uint128_t period_numerator;
	__uint128_t latest_wide;
	uint64_t expected_cycle;
	uint64_t expected_deadline;
	uint64_t latest_cycle;
	uint64_t current_deadline;
	uint64_t next_deadline;
	uint64_t elapsed;
	int res;

	if (state == NULL || result == NULL)
		return -EINVAL;
	if (!state->active)
		return -EPIPE;
	if ((res = aaudio_schedule_validate(duration, rate)) < 0)
		return res;

	next = *state;
	if (duration != next.duration || rate != next.rate) {
		if ((res = aaudio_schedule_deadline(&next, next.next_cycle,
				&expected_deadline)) < 0)
			return res;
		next.epoch_nsec = expected_deadline;
		next.next_cycle = 0;
		next.duration = duration;
		next.rate = rate;
	}

	expected_cycle = next.next_cycle;
	if ((res = aaudio_schedule_deadline(&next, expected_cycle,
			&expected_deadline)) < 0)
		return res;
	if (now < expected_deadline)
		return -EAGAIN;

	period_numerator = (__uint128_t)duration * AAUDIO_NSEC_PER_SEC;
	latest_wide = (__uint128_t)(now - next.epoch_nsec) * rate;
	latest_wide /= period_numerator;
	if (latest_wide > UINT64_MAX)
		return -ERANGE;
	latest_cycle = (uint64_t)latest_wide;
	if (latest_cycle < expected_cycle)
		latest_cycle = expected_cycle;

	if ((res = aaudio_schedule_deadline(&next, latest_cycle,
			&current_deadline)) < 0)
		return res;
	if (latest_cycle == UINT64_MAX)
		return -ERANGE;
	if ((res = aaudio_schedule_deadline(&next, latest_cycle + 1,
			&next_deadline)) < 0)
		return res;

	/* Integer-floor deadlines can put the next cycle exactly at now. */
	while (next_deadline <= now) {
		latest_cycle++;
		current_deadline = next_deadline;
		if (latest_cycle == UINT64_MAX)
			return -ERANGE;
		if ((res = aaudio_schedule_deadline(&next, latest_cycle + 1,
				&next_deadline)) < 0)
			return res;
	}

	if (latest_cycle - expected_cycle == UINT64_MAX)
		return -ERANGE;
	elapsed = latest_cycle - expected_cycle + 1;
	next.next_cycle = latest_cycle + 1;
	output = (struct aaudio_schedule_result) {
		.nsec = current_deadline,
		.next_nsec = next_deadline,
		.elapsed_cycles = elapsed,
		.skipped_cycles = elapsed - 1,
	};
	*state = next;
	*result = output;
	return 0;
}

#endif
