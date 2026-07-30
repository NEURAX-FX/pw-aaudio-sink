/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "aaudio-api.h"

#define PROBE_CHANNELS 2
#define PROBE_RATE 96000

struct probe_state {
	atomic_uint_fast64_t callbacks;
	atomic_uint_fast64_t frames;
	atomic_int error;
};

static aaudio_data_callback_result_t on_data(AAudioStream *stream,
		void *user_data, void *audio_data, int32_t num_frames)
{
	struct probe_state *state = user_data;

	(void)stream;
	memset(audio_data, 0,
			(size_t)num_frames * PROBE_CHANNELS * sizeof(float));
	atomic_fetch_add_explicit(&state->callbacks, 1, memory_order_relaxed);
	atomic_fetch_add_explicit(&state->frames, (uint64_t)num_frames,
			memory_order_relaxed);
	return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void on_error(AAudioStream *stream, void *user_data,
		aaudio_result_t error)
{
	struct probe_state *state = user_data;
	int expected = AAUDIO_OK;

	(void)stream;
	atomic_compare_exchange_strong_explicit(&state->error, &expected, error,
			memory_order_relaxed, memory_order_relaxed);
}

static void sleep_millis(long millis)
{
	const struct timespec delay = {
		.tv_sec = millis / 1000,
		.tv_nsec = (millis % 1000) * 1000000L,
	};

	nanosleep(&delay, NULL);
}

static int wait_for_callbacks(struct probe_state *state)
{
	unsigned int i;

	for (i = 0; i < 50; i++) {
		if (atomic_load_explicit(&state->callbacks,
					memory_order_relaxed) > 0)
			return 0;
		if (atomic_load_explicit(&state->error, memory_order_relaxed) !=
				AAUDIO_OK)
			return -1;
		sleep_millis(100);
	}
	return -1;
}

static int wait_for_stopped(AAudioStream *stream)
{
	aaudio_stream_state_t current;
	unsigned int i;

	current = AAudioStream_getState(stream);
	for (i = 0; i < 20 && current != AAUDIO_STREAM_STATE_STOPPED; i++) {
		aaudio_stream_state_t next = AAUDIO_STREAM_STATE_UNKNOWN;
		aaudio_result_t result;

		result = AAudioStream_waitForStateChange(stream, current, &next,
				250000000L);
		if (result != AAUDIO_OK && result != AAUDIO_ERROR_TIMEOUT) {
			fprintf(stderr, "waitForStateChange failed: %s\n",
					AAudio_convertResultToText(result));
			return -1;
		}
		current = next;
	}
	return current == AAUDIO_STREAM_STATE_STOPPED ? 0 : -1;
}

static int run_cycle(unsigned int cycle, unsigned int seconds)
{
	AAudioStreamBuilder *builder = NULL;
	AAudioStream *stream = NULL;
	struct probe_state state = { 0 };
	aaudio_result_t result;
	char cfi_error[128];
	int status = -1;

	result = AAudio_createStreamBuilder(&builder);
	if (result != AAUDIO_OK) {
		fprintf(stderr, "createStreamBuilder failed: %s\n",
				AAudio_convertResultToText(result));
		goto done;
	}
	AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
	AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
	AAudioStreamBuilder_setSampleRate(builder, PROBE_RATE);
	AAudioStreamBuilder_setChannelCount(builder, PROBE_CHANNELS);
	AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
	AAudioStreamBuilder_setPerformanceMode(builder,
			AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
	AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_MEDIA);
	AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MUSIC);
	if (aaudio_api_allow_callback((uintptr_t)on_data,
			cfi_error, sizeof(cfi_error)) < 0 ||
			aaudio_api_allow_callback((uintptr_t)on_error,
			cfi_error, sizeof(cfi_error)) < 0) {
		fprintf(stderr, "callback registration failed: %s\n", cfi_error);
		goto done;
	}
	AAudioStreamBuilder_setDataCallback(builder, on_data, &state);
	AAudioStreamBuilder_setErrorCallback(builder, on_error, &state);

	result = AAudioStreamBuilder_openStream(builder, &stream);
	if (result != AAUDIO_OK) {
		fprintf(stderr, "openStream failed: %s\n",
				AAudio_convertResultToText(result));
		goto done;
	}
	result = AAudioStreamBuilder_delete(builder);
	builder = NULL;
	if (result != AAUDIO_OK) {
		fprintf(stderr, "builder delete failed: %s\n",
				AAudio_convertResultToText(result));
		goto done;
	}

	if (AAudioStream_getFormat(stream) != AAUDIO_FORMAT_PCM_FLOAT ||
			AAudioStream_getSampleRate(stream) != PROBE_RATE ||
			AAudioStream_getChannelCount(stream) != PROBE_CHANNELS) {
		fprintf(stderr,
				"negotiation mismatch: format=%d rate=%d channels=%d\n",
				AAudioStream_getFormat(stream),
				AAudioStream_getSampleRate(stream),
				AAudioStream_getChannelCount(stream));
		goto done;
	}

	result = AAudioStream_requestStart(stream);
	if (result != AAUDIO_OK) {
		fprintf(stderr, "requestStart failed: %s\n",
				AAudio_convertResultToText(result));
		goto done;
	}
	if (wait_for_callbacks(&state) < 0) {
		fprintf(stderr, "data callback timeout or error=%d\n",
				atomic_load_explicit(&state.error, memory_order_relaxed));
		goto done;
	}

	for (unsigned int i = 0; i < seconds * 10; i++) {
		if (atomic_load_explicit(&state.error, memory_order_relaxed) !=
				AAUDIO_OK) {
			fprintf(stderr, "AAudio callback error=%d\n",
					atomic_load_explicit(&state.error,
							memory_order_relaxed));
			goto done;
		}
		sleep_millis(100);
	}

	result = AAudioStream_requestStop(stream);
	if (result != AAUDIO_OK || wait_for_stopped(stream) < 0) {
		fprintf(stderr, "stop failed: %s\n",
				AAudio_convertResultToText(result));
		goto done;
	}
	printf("cycle=%u callbacks=%llu frames=%llu xruns=%d\n",
			cycle,
			(unsigned long long)atomic_load_explicit(&state.callbacks,
					memory_order_relaxed),
			(unsigned long long)atomic_load_explicit(&state.frames,
					memory_order_relaxed),
			AAudioStream_getXRunCount(stream));
	if (AAudioStream_getXRunCount(stream) != 0)
		goto done;
	status = 0;

done:
	if (stream != NULL) {
		result = AAudioStream_close(stream);
		if (result != AAUDIO_OK) {
			fprintf(stderr, "close failed: %s\n",
					AAudio_convertResultToText(result));
			status = -1;
		}
	}
	if (builder != NULL)
		AAudioStreamBuilder_delete(builder);
	return status;
}

int main(void)
{
	char error[256];
	unsigned int cycle;

	if (aaudio_api_init(error, sizeof(error)) < 0) {
		fprintf(stderr, "AAudio API initialization failed: %s\n", error);
		return 1;
	}
	for (cycle = 1; cycle <= 5; cycle++) {
		if (run_cycle(cycle, cycle == 1 ? 10 : 1) < 0)
			return 1;
	}
	puts("aaudio-hybris-probe: PASS");
	return 0;
}
