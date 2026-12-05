/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include <spa/buffer/meta.h>
#include <spa/node/io.h>
#include <spa/node/keys.h>
#include <spa/node/node.h>
#include <spa/node/utils.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/latency-utils.h>
#include <spa/param/param.h>
#include <spa/pod/filter.h>
#include <spa/support/log.h>
#include <spa/support/loop.h>
#include <spa/support/plugin.h>
#include <spa/support/system.h>
#include <spa/utils/keys.h>
#include <spa/utils/result.h>
#include <spa/utils/string.h>

#include "aaudio-buffer-io.h"
#include "aaudio-config.h"
#include "aaudio-ring.h"
#include "aaudio-schedule.h"

#undef SPA_LOG_TOPIC_DEFAULT
#define SPA_LOG_TOPIC_DEFAULT &log_topic
SPA_LOG_TOPIC_DEFINE_STATIC(log_topic, "spa.aaudio.sink");

#define AAUDIO_SINK_FACTORY_NAME "api.aaudio.pcm.sink"
#define DEFAULT_QUANTUM_LIMIT 8192u
#define MAX_BUFFERS 16u
#define PARAM_INFO(p_id, p_flags) ((struct spa_param_info) { \
	.id = (p_id), .flags = (p_flags), .user = 0 })

enum port_param_index {
	PORT_PARAM_ENUM_FORMAT,
	PORT_PARAM_FORMAT,
	PORT_PARAM_IO,
	PORT_PARAM_BUFFERS,
	PORT_PARAM_META,
	PORT_PARAM_LATENCY,
	N_PORT_PARAMS,
};

enum producer_state {
	PRODUCER_IDLE,
	PRODUCER_PREFILL,
	PRODUCER_RUNNING,
	PRODUCER_DRAINING,
};

enum control_op {
	CONTROL_START,
	CONTROL_STOP_CLOSE,
	CONTROL_RECONNECT,
};

struct control_request {
	enum control_op op;
	AAudioStream *expected_stream;
	aaudio_result_t error;
};

struct buffer {
	uint32_t id;
	struct spa_buffer *buffer;
};

struct port {
	uint64_t info_all;
	struct spa_port_info info;
	struct spa_param_info params[N_PORT_PARAMS];
	struct spa_io_buffers *io;
	bool have_format;
	struct spa_audio_info current_format;
	uint32_t frame_size;
	struct buffer buffers[MAX_BUFFERS];
	uint32_t n_buffers;
};

struct impl {
	struct spa_handle handle;
	struct spa_node node;
	struct spa_log *log;
	struct spa_loop *main_loop;
	struct spa_loop *data_loop;
	struct spa_system *data_system;
	uint32_t quantum_limit;
	struct aaudio_config config;
	AAudioStream *stream;
	int32_t actual_rate;
	int32_t actual_channels;
	aaudio_format_t actual_format;
	int32_t device_id;
	int32_t session_id;
	int32_t buffer_capacity;
	int32_t buffer_size;
	int32_t frames_per_burst;
	int32_t frames_per_callback;
	uint32_t frame_size;
	int64_t reported_delay_frames;
	atomic_bool closing;
	atomic_bool active;
	atomic_bool want_started;
	atomic_bool reconnect_pending;
	atomic_int last_error;
	atomic_uint callback_depth;
	atomic_uint max_callback_frames;
	atomic_uint_fast64_t callback_count;
	atomic_uint_fast64_t timer_cycle_count;
	atomic_uint_fast64_t timer_skipped_cycles;
	atomic_uint_fast64_t timer_invalid_config;
	atomic_uint_fast64_t timer_ready_errors;
	atomic_uint_fast64_t underrun_count;
	atomic_uint_fast64_t process_count;
	atomic_uint_fast64_t process_have_data;
	atomic_uint_fast64_t process_no_io;
	atomic_uint_fast64_t process_not_have_data;
	atomic_uint_fast64_t process_invalid_buffer;
	atomic_uint_fast64_t process_inactive;
	atomic_uint_fast64_t process_invalid_source;
	atomic_uint_fast64_t process_zero_frames;
	atomic_uint_fast64_t copied_frames;
	atomic_int last_io_status;
	atomic_uint last_chunk_size;
	atomic_uint last_copied_frames;
	struct aaudio_ring ring;
	atomic_uint prefill_quantum_frames;
	atomic_uint ring_target_frames;
	atomic_uint ring_start_fill_frames;
	atomic_uint ring_low_water_frames;
	sem_t drain_done;
	bool producer_sync_initialized;
	atomic_int producer_state;
	atomic_bool drain_notified;
	atomic_uint ring_high_water_frames;
	atomic_uint_fast64_t drain_timeouts;
	uint64_t info_all;
	struct spa_node_info info;
	struct spa_param_info params[1];
	_Atomic(struct spa_io_clock *) clock;
	_Atomic(struct spa_io_position *) position;
	struct spa_fraction driver_rate;
	uint32_t driver_duration;
	struct spa_source timer_source;
	struct itimerspec timer_spec;
	struct aaudio_schedule schedule;
	bool timer_source_added;
	bool timer_running;
	bool clock_started;
	struct spa_latency_info latency[2];
	struct spa_hook_list hooks;
	struct spa_callbacks callbacks;
	struct port port;
};

#define CHECK_PORT(direction, port_id) \
	((direction) == SPA_DIRECTION_INPUT && (port_id) == 0)

static int do_control(struct spa_loop *loop, bool async, uint32_t seq,
		const void *data, size_t size, void *user_data);

static int queue_control(struct impl *this,
		const struct control_request *request)
{
	return spa_loop_invoke(this->main_loop, do_control, SPA_ID_INVALID,
			request, sizeof(*request), false, this);
}

static uint64_t monotonic_nsec(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * SPA_NSEC_PER_SEC + (uint64_t)ts.tv_nsec;
}

static uint64_t frames_to_nsec(uint64_t frames, uint32_t rate)
{
	return frames * SPA_NSEC_PER_SEC / rate;
}

static uint32_t atomic_max_u32(atomic_uint *target, uint32_t value)
{
	uint32_t current = atomic_load_explicit(target, memory_order_relaxed);

	while (current < value && !atomic_compare_exchange_weak_explicit(target,
			&current, value, memory_order_relaxed, memory_order_relaxed))
		;
	return SPA_MAX(current, value);
}

static void drain_semaphore(sem_t *sem)
{
	while (sem_trywait(sem) == 0)
		;
}

static int sem_wait_relative(sem_t *sem, uint64_t timeout_nsec)
{
	struct timespec deadline;
	int res;

	clock_gettime(CLOCK_REALTIME, &deadline);
	deadline.tv_sec += timeout_nsec / SPA_NSEC_PER_SEC;
	deadline.tv_nsec += timeout_nsec % SPA_NSEC_PER_SEC;
	if (deadline.tv_nsec >= (long)SPA_NSEC_PER_SEC) {
		deadline.tv_sec++;
		deadline.tv_nsec -= SPA_NSEC_PER_SEC;
	}
	do {
		res = sem_timedwait(sem, &deadline);
	} while (res < 0 && errno == EINTR);
	if (res == 0)
		return 0;
	return errno == ETIMEDOUT ? -ETIMEDOUT : -errno;
}

static int check_position_config(struct impl *this)
{
	struct spa_io_position *position = atomic_load_explicit(&this->position,
			memory_order_acquire);
	uint64_t duration = this->driver_duration;
	struct spa_fraction rate = this->driver_rate;

	if (position != NULL) {
		duration = position->clock.target_duration;
		rate = position->clock.target_rate;
	}
	if (duration == 0 || duration > this->quantum_limit ||
			duration > UINT32_MAX || rate.num != 1 || rate.denom == 0)
		return -EIO;
	this->driver_duration = (uint32_t)duration;
	this->driver_rate = rate;
	return 0;
}

static bool is_following(struct impl *this)
{
	struct spa_io_clock *clock = atomic_load_explicit(&this->clock,
			memory_order_acquire);
	struct spa_io_position *position = atomic_load_explicit(&this->position,
			memory_order_acquire);

	return clock != NULL && position != NULL &&
			position->clock.id != clock->id;
}

static int set_timer_timeout(struct impl *this, uint64_t next_nsec)
{
	memset(&this->timer_spec, 0, sizeof(this->timer_spec));
	if (next_nsec != 0) {
		this->timer_spec.it_value.tv_sec = next_nsec / SPA_NSEC_PER_SEC;
		this->timer_spec.it_value.tv_nsec = next_nsec % SPA_NSEC_PER_SEC;
	}
	return spa_system_timerfd_settime(this->data_system,
			this->timer_source.fd, SPA_FD_TIMER_ABSTIME,
			&this->timer_spec, NULL);
}

static int do_set_graph_timer(struct spa_loop *loop, bool async, uint32_t seq,
		const void *data, size_t size, void *user_data)
{
	struct impl *this = user_data;
	struct timespec now;
	bool enabled;
	int res;

	(void)loop;
	(void)async;
	(void)seq;
	if (data == NULL || size < sizeof(enabled))
		return -EINVAL;
	memcpy(&enabled, data, sizeof(enabled));
	if (!enabled || is_following(this) ||
			!atomic_load_explicit(&this->active, memory_order_acquire) ||
			atomic_load_explicit(&this->closing, memory_order_acquire)) {
		this->timer_running = false;
		this->clock_started = false;
		aaudio_schedule_stop(&this->schedule);
		return set_timer_timeout(this, 0);
	}
	if ((res = check_position_config(this)) < 0)
		goto invalid;
	if ((res = spa_system_clock_gettime(this->data_system,
			CLOCK_MONOTONIC, &now)) < 0)
		goto invalid;
	if ((res = aaudio_schedule_start(&this->schedule,
			SPA_TIMESPEC_TO_NSEC(&now), this->driver_duration,
			this->driver_rate.denom)) < 0)
		goto invalid;
	this->timer_running = true;
	this->clock_started = false;
	if ((res = set_timer_timeout(this, this->schedule.epoch_nsec)) < 0)
		goto invalid;
	return 0;

invalid:
	atomic_fetch_add_explicit(&this->timer_invalid_config, 1,
			memory_order_relaxed);
	this->timer_running = false;
	this->clock_started = false;
	aaudio_schedule_stop(&this->schedule);
	set_timer_timeout(this, 0);
	return res;
}

static int set_graph_timer(struct impl *this, bool enabled)
{
	if (this->data_loop == NULL || !this->timer_source_added)
		return enabled ? -EIO : 0;
	return spa_loop_locked(this->data_loop, do_set_graph_timer,
			SPA_ID_INVALID, &enabled, sizeof(enabled), this);
}

static void graph_timer_event(struct spa_source *source)
{
	struct impl *this = source->data;
	struct aaudio_schedule_result tick;
	struct spa_io_clock *clock;
	struct timespec now;
	__uint128_t advance;
	uint64_t expirations;
	uint64_t expected_deadline;
	int res;

	res = spa_system_timerfd_read(this->data_system, source->fd,
			&expirations);
	if (res < 0) {
		if (res != -EAGAIN)
			spa_log_error(this->log, "AAudio graph timer read failed: %s",
					spa_strerror(res));
		return;
	}
	if (!this->timer_running ||
			!atomic_load_explicit(&this->active, memory_order_acquire) ||
			atomic_load_explicit(&this->closing, memory_order_acquire) ||
			is_following(this)) {
		this->timer_running = false;
		this->clock_started = false;
		aaudio_schedule_stop(&this->schedule);
		set_timer_timeout(this, 0);
		return;
	}
	if ((res = check_position_config(this)) < 0)
		goto invalid;
	if ((res = spa_system_clock_gettime(this->data_system,
			CLOCK_MONOTONIC, &now)) < 0)
		goto invalid;
	res = aaudio_schedule_tick(&this->schedule, SPA_TIMESPEC_TO_NSEC(&now),
			this->driver_duration, this->driver_rate.denom, &tick);
	if (res == -EAGAIN) {
		if (aaudio_schedule_deadline(&this->schedule,
				this->schedule.next_cycle, &expected_deadline) == 0)
			set_timer_timeout(this, expected_deadline);
		return;
	}
	if (res < 0)
		goto invalid;

	clock = atomic_load_explicit(&this->clock, memory_order_acquire);
	if (clock != NULL) {
		advance = (__uint128_t)tick.skipped_cycles *
				this->driver_duration;
		if (this->clock_started)
			advance += clock->duration;
		if (advance > UINT64_MAX - clock->position) {
			res = -ERANGE;
			goto invalid;
		}
		clock->nsec = tick.nsec;
		clock->rate = this->driver_rate;
		clock->position += (uint64_t)advance;
		clock->duration = this->driver_duration;
		clock->delay = this->reported_delay_frames +
				aaudio_ring_fill_frames(&this->ring);
		clock->rate_diff = 1.0;
		clock->next_nsec = tick.next_nsec;
	}
	this->clock_started = true;
	atomic_fetch_add_explicit(&this->timer_cycle_count, 1,
			memory_order_relaxed);
	atomic_fetch_add_explicit(&this->timer_skipped_cycles,
			tick.skipped_cycles, memory_order_relaxed);
	if (this->port.io != NULL &&
			this->port.io->status != SPA_STATUS_HAVE_DATA)
		this->port.io->status = SPA_STATUS_NEED_DATA;
	res = spa_node_call_ready(&this->callbacks, SPA_STATUS_NEED_DATA);
	if (res < 0)
		atomic_fetch_add_explicit(&this->timer_ready_errors, 1,
				memory_order_relaxed);
	if ((res = set_timer_timeout(this, tick.next_nsec)) < 0)
		goto invalid;
	return;

invalid:
	atomic_fetch_add_explicit(&this->timer_invalid_config, 1,
			memory_order_relaxed);
	spa_log_error(this->log, "AAudio graph timer stopped: %s",
			spa_strerror(res));
	this->timer_running = false;
	this->clock_started = false;
	aaudio_schedule_stop(&this->schedule);
	set_timer_timeout(this, 0);
}

static int init_producer_sync(struct impl *this)
{
	if (sem_init(&this->drain_done, 0, 0) < 0)
		return -errno;
	this->producer_sync_initialized = true;
	return 0;
}

static void clear_producer_sync(struct impl *this)
{
	if (this->producer_sync_initialized) {
		sem_destroy(&this->drain_done);
		this->producer_sync_initialized = false;
	}
	aaudio_ring_clear(&this->ring);
}

static aaudio_data_callback_result_t data_callback(AAudioStream *stream,
		void *userdata, void *audio_data, int32_t num_frames)
{
	struct impl *this = userdata;
	int state;
	uint32_t read_frames;
	uint32_t fill;
	uint32_t peak;

	(void)stream;
	if (audio_data == NULL || num_frames <= 0)
		return AAUDIO_CALLBACK_RESULT_STOP;
	if (!atomic_load_explicit(&this->active, memory_order_acquire)) {
		memset(audio_data, 0, (size_t)num_frames * this->frame_size);
		return AAUDIO_CALLBACK_RESULT_STOP;
	}

	atomic_fetch_add_explicit(&this->callback_depth, 1,
			memory_order_acq_rel);
	atomic_fetch_add_explicit(&this->callback_count, 1,
			memory_order_relaxed);
	peak = atomic_max_u32(&this->max_callback_frames, (uint32_t)num_frames);
	state = atomic_load_explicit(&this->producer_state, memory_order_acquire);
	fill = aaudio_ring_fill_frames(&this->ring);
	if (state == PRODUCER_PREFILL) {
		uint32_t quantum = atomic_load_explicit(&this->prefill_quantum_frames,
				memory_order_acquire);
		int32_t period = SPA_MAX(this->frames_per_callback, this->frames_per_burst);
		uint32_t callback_frames = SPA_MAX(peak, (uint32_t)SPA_MAX(period, 0));
		uint32_t target = aaudio_ring_prefill_target(callback_frames, quantum,
				this->ring.capacity_frames, this->quantum_limit);
		int expected = PRODUCER_PREFILL;

		if (fill < target) {
			memset(audio_data, 0, (size_t)num_frames * this->frame_size);
			goto done;
		}
		if (atomic_compare_exchange_strong_explicit(&this->producer_state,
				&expected, PRODUCER_RUNNING, memory_order_acq_rel,
				memory_order_acquire)) {
			atomic_store_explicit(&this->ring_target_frames, target,
					memory_order_relaxed);
			atomic_store_explicit(&this->ring_start_fill_frames, fill,
					memory_order_relaxed);
			state = PRODUCER_RUNNING;
		} else {
			state = expected;
		}
	}
	if (state == PRODUCER_RUNNING && fill < atomic_load_explicit(
			&this->ring_low_water_frames, memory_order_relaxed))
		atomic_store_explicit(&this->ring_low_water_frames, fill,
				memory_order_relaxed);
	read_frames = aaudio_ring_read_frames(&this->ring, audio_data,
			(uint32_t)num_frames);
	if (read_frames < (uint32_t)num_frames) {
		memset(SPA_PTROFF(audio_data,
				(size_t)read_frames * this->frame_size, void), 0,
				(size_t)((uint32_t)num_frames - read_frames) *
				this->frame_size);
		if (state == PRODUCER_RUNNING)
			atomic_fetch_add_explicit(&this->underrun_count, 1,
					memory_order_relaxed);
	}
	if (state == PRODUCER_DRAINING &&
			aaudio_ring_fill_frames(&this->ring) == 0 &&
			!atomic_exchange_explicit(&this->drain_notified, true,
				memory_order_acq_rel))
		sem_post(&this->drain_done);

done:
	atomic_fetch_sub_explicit(&this->callback_depth, 1,
			memory_order_acq_rel);
	return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void error_callback(AAudioStream *stream, void *userdata,
		aaudio_result_t error)
{
	struct impl *this = userdata;
	struct control_request request = {
		.op = CONTROL_RECONNECT,
		.expected_stream = stream,
		.error = error,
	};

	atomic_store_explicit(&this->last_error, error, memory_order_release);
	atomic_store_explicit(&this->active, false, memory_order_release);
	atomic_store_explicit(&this->producer_state, PRODUCER_IDLE,
			memory_order_release);
	if (this->producer_sync_initialized)
		sem_post(&this->drain_done);
	if (atomic_load_explicit(&this->closing, memory_order_acquire))
		return;
	if (!atomic_exchange_explicit(&this->reconnect_pending, true,
			memory_order_acq_rel) && queue_control(this, &request) < 0)
		atomic_store_explicit(&this->reconnect_pending, false,
				memory_order_release);
}

static void log_stream_settings(struct impl *this)
{
	spa_log_info(this->log,
			"AAudio stream opened: device_id=%d, session_id=%d, "
			"sharing_mode=%s, performance_mode=%s, state=%s, "
			"format=%d, rate=%d, channels=%d, capacity=%d, "
			"buffer_size=%d, frames_per_burst=%d, "
			"frames_per_callback=%d, ring_capacity=%u",
			this->device_id, this->session_id,
			aaudio_sharing_mode_name(AAudioStream_getSharingMode(this->stream)),
			aaudio_performance_mode_name(
				AAudioStream_getPerformanceMode(this->stream)),
			AAudio_convertStreamStateToText(AAudioStream_getState(this->stream)),
			this->actual_format, this->actual_rate, this->actual_channels,
			this->buffer_capacity, this->buffer_size,
			this->frames_per_burst, this->frames_per_callback,
			this->ring.capacity_frames);
}

static int configure_ring(struct impl *this)
{
	uint32_t callback_period;
	uint32_t graph_period;
	uint32_t max_callback;
	uint64_t capacity;

	callback_period = this->frames_per_callback > 0 ?
			(uint32_t)this->frames_per_callback :
			(uint32_t)SPA_MAX(this->frames_per_burst, 0);
	if (callback_period == 0)
		callback_period = 256;
	graph_period = SPA_MAX(callback_period, 1024u);
	graph_period = SPA_MIN(graph_period, this->quantum_limit);
	this->driver_rate = SPA_FRACTION(1, this->actual_rate);
	this->driver_duration = graph_period;
	max_callback = SPA_MAX(callback_period,
			(uint32_t)SPA_MAX(SPA_MAX(this->buffer_capacity, this->buffer_size), 0));
	/* Budget for prefill even at the largest quantum, plus a whole write. */
	capacity = max_callback + (AAUDIO_RING_PREFILL_QUANTA + 1u) *
			(uint64_t)this->quantum_limit;
	if (capacity > UINT32_MAX)
		return -EOVERFLOW;

	aaudio_ring_clear(&this->ring);
	return aaudio_ring_init(&this->ring, this->frame_size, (uint32_t)capacity);
}

static int open_aaudio_stream(struct impl *this)
{
	AAudioStreamBuilder *builder = NULL;
	AAudioStream *stream = NULL;
	aaudio_result_t result;
	aaudio_result_t delete_result;
	uint64_t delay;
	int api_level;
	int res = -EIO;

	if (this->stream != NULL)
		return 0;
	api_level = aaudio_api_get_device_api_level();
	if (api_level < 28) {
		spa_log_error(this->log,
				"AAudio sink requires Android API 28 or newer; device is %d",
				api_level);
		return -ENOTSUP;
	}

	result = AAudio_createStreamBuilder(&builder);
	if (result != AAUDIO_OK) {
		spa_log_error(this->log, "AAudio_createStreamBuilder failed: %s",
				AAudio_convertResultToText(result));
		goto done;
	}
	AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
	AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_MEDIA);
	AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MUSIC);
	AAudioStreamBuilder_setPerformanceMode(builder,
			this->config.performance_mode);
	AAudioStreamBuilder_setSharingMode(builder, this->config.sharing_mode);
	AAudioStreamBuilder_setFormat(builder, this->config.aaudio_format);
	AAudioStreamBuilder_setSampleRate(builder, this->config.rate);
	AAudioStreamBuilder_setChannelCount(builder, this->config.channels);
	if (this->config.buffer_capacity > 0)
		AAudioStreamBuilder_setBufferCapacityInFrames(builder,
				this->config.buffer_capacity);
	if (this->config.frames_per_callback > 0)
		AAudioStreamBuilder_setFramesPerDataCallback(builder,
				this->config.frames_per_callback);
	if (this->config.session_id != AAUDIO_SESSION_ID_NONE)
		AAudioStreamBuilder_setSessionId(builder, this->config.session_id);
	if (aaudio_api_allow_callback((uintptr_t)data_callback, NULL, 0) < 0 ||
			aaudio_api_allow_callback((uintptr_t)error_callback, NULL, 0) < 0) {
		spa_log_error(this->log,
				"failed to register AAudio callbacks with Android CFI");
		goto done;
	}
	AAudioStreamBuilder_setDataCallback(builder, data_callback, this);
	AAudioStreamBuilder_setErrorCallback(builder, error_callback, this);

	result = AAudioStreamBuilder_openStream(builder, &stream);
	delete_result = AAudioStreamBuilder_delete(builder);
	builder = NULL;
	if (result != AAUDIO_OK) {
		spa_log_error(this->log, "AAudioStreamBuilder_openStream failed: %s",
				AAudio_convertResultToText(result));
		goto done;
	}
	if (delete_result != AAUDIO_OK) {
		spa_log_error(this->log, "AAudioStreamBuilder_delete failed: %s",
				AAudio_convertResultToText(delete_result));
		goto done;
	}

	this->actual_format = AAudioStream_getFormat(stream);
	this->actual_rate = AAudioStream_getSampleRate(stream);
	this->actual_channels = AAudioStream_getChannelCount(stream);
	if (this->actual_format != this->config.aaudio_format ||
			this->actual_rate != (int32_t)this->config.rate ||
			this->actual_channels != (int32_t)this->config.channels) {
		spa_log_error(this->log,
				"AAudio changed the fixed format: requested %d/%u/%u, "
				"received %d/%d/%d",
				this->config.aaudio_format, this->config.rate,
				this->config.channels, this->actual_format,
				this->actual_rate, this->actual_channels);
		res = -ENOTSUP;
		goto done;
	}

	this->device_id = AAudioStream_getDeviceId(stream);
	this->session_id = AAudioStream_getSessionId(stream);
	this->buffer_capacity = AAudioStream_getBufferCapacityInFrames(stream);
	this->buffer_size = AAudioStream_getBufferSizeInFrames(stream);
	this->frames_per_burst = AAudioStream_getFramesPerBurst(stream);
	this->frames_per_callback = AAudioStream_getFramesPerDataCallback(stream);
	this->frame_size = (this->actual_format == AAUDIO_FORMAT_PCM_I16 ?
			2u : 4u) * (uint32_t)this->actual_channels;
	if ((res = configure_ring(this)) < 0) {
		spa_log_error(this->log, "failed to allocate AAudio ring: %s",
				spa_strerror(res));
		goto done;
	}
	if (this->config.latency_ms >= 0) {
		delay = (uint64_t)this->actual_rate * this->config.latency_ms / 1000u;
	} else {
		delay = this->buffer_size > 0 ? (uint32_t)this->buffer_size / 2u : 0;
	}
	this->reported_delay_frames = SPA_MIN(delay, (uint64_t)INT64_MAX);
	this->latency[SPA_DIRECTION_INPUT].min_rate =
			this->latency[SPA_DIRECTION_INPUT].max_rate =
			(uint32_t)SPA_MIN(delay, UINT32_MAX);
	this->stream = stream;
	stream = NULL;
	atomic_store_explicit(&this->last_error, AAUDIO_OK, memory_order_release);
	log_stream_settings(this);
	res = 0;

done:
	if (builder != NULL) {
		delete_result = AAudioStreamBuilder_delete(builder);
		if (delete_result != AAUDIO_OK)
			spa_log_warn(this->log, "AAudioStreamBuilder_delete failed: %s",
					AAudio_convertResultToText(delete_result));
	}
	if (stream != NULL)
		AAudioStream_close(stream);
	return res;
}

static void log_rt_stats(struct impl *this)
{
	uint32_t low_water = atomic_load_explicit(&this->ring_low_water_frames,
			memory_order_relaxed);

	spa_log_info(this->log,
			"AAudio stats: callbacks=%" PRIuFAST64
			", timer_cycles=%" PRIuFAST64
			", timer_skipped=%" PRIuFAST64
			", timer_invalid=%" PRIuFAST64
			", timer_ready_errors=%" PRIuFAST64
			", underruns=%" PRIuFAST64 ", max_callback_frames=%u, "
			"process=%" PRIuFAST64 ", have_data=%" PRIuFAST64
			", no_io=%" PRIuFAST64 ", not_have_data=%" PRIuFAST64
			", invalid_buffer=%" PRIuFAST64 ", inactive=%" PRIuFAST64
			", invalid_source=%" PRIuFAST64 ", zero_frames=%" PRIuFAST64
			", copied_frames=%" PRIuFAST64 ", last_status=%d, "
			"last_chunk=%u, last_copied=%u, ring_fill=%u, "
			"ring_target=%u, ring_start_fill=%u, ring_capacity=%u, "
			"ring_low_water=%u, ring_high_water=%u, "
			"drain_timeouts=%" PRIuFAST64 ", producer_state=%d",
			atomic_load_explicit(&this->callback_count, memory_order_relaxed),
			atomic_load_explicit(&this->timer_cycle_count,
				memory_order_relaxed),
			atomic_load_explicit(&this->timer_skipped_cycles,
				memory_order_relaxed),
			atomic_load_explicit(&this->timer_invalid_config,
				memory_order_relaxed),
			atomic_load_explicit(&this->timer_ready_errors,
				memory_order_relaxed),
			atomic_load_explicit(&this->underrun_count,
				memory_order_relaxed),
			atomic_load_explicit(&this->max_callback_frames,
				memory_order_relaxed),
			atomic_load_explicit(&this->process_count, memory_order_relaxed),
			atomic_load_explicit(&this->process_have_data,
				memory_order_relaxed),
			atomic_load_explicit(&this->process_no_io, memory_order_relaxed),
			atomic_load_explicit(&this->process_not_have_data,
				memory_order_relaxed),
			atomic_load_explicit(&this->process_invalid_buffer,
				memory_order_relaxed),
			atomic_load_explicit(&this->process_inactive,
				memory_order_relaxed),
			atomic_load_explicit(&this->process_invalid_source,
				memory_order_relaxed),
			atomic_load_explicit(&this->process_zero_frames,
				memory_order_relaxed),
			atomic_load_explicit(&this->copied_frames,
				memory_order_relaxed),
			atomic_load_explicit(&this->last_io_status,
				memory_order_relaxed),
			atomic_load_explicit(&this->last_chunk_size,
				memory_order_relaxed),
			atomic_load_explicit(&this->last_copied_frames,
				memory_order_relaxed),
			aaudio_ring_fill_frames(&this->ring),
			atomic_load_explicit(&this->ring_target_frames, memory_order_relaxed),
			atomic_load_explicit(&this->ring_start_fill_frames, memory_order_relaxed),
			this->ring.capacity_frames, low_water == UINT32_MAX ? 0 : low_water,
			atomic_load_explicit(&this->ring_high_water_frames,
				memory_order_relaxed),
			atomic_load_explicit(&this->drain_timeouts,
				memory_order_relaxed),
			atomic_load_explicit(&this->producer_state,
				memory_order_relaxed));
}

static bool stream_is_stopped(aaudio_stream_state_t state)
{
	return state == AAUDIO_STREAM_STATE_OPEN ||
			state == AAUDIO_STREAM_STATE_STOPPED ||
			state == AAUDIO_STREAM_STATE_CLOSING ||
			state == AAUDIO_STREAM_STATE_CLOSED ||
			state == AAUDIO_STREAM_STATE_DISCONNECTED;
}

static int wait_for_stream_stop(struct impl *this, AAudioStream *stream,
		aaudio_stream_state_t state)
{
	uint64_t deadline = monotonic_nsec() + 2 * SPA_NSEC_PER_SEC;

	while (!stream_is_stopped(state)) {
		aaudio_stream_state_t next_state = state;
		aaudio_result_t result;
		uint64_t now = monotonic_nsec();

		if (now >= deadline) {
			spa_log_warn(this->log, "timed out draining AAudio stream in %s",
					AAudio_convertStreamStateToText(state));
			return -ETIMEDOUT;
		}
		result = AAudioStream_waitForStateChange(stream, state, &next_state,
				(int64_t)(deadline - now));
		if (result == AAUDIO_ERROR_TIMEOUT) {
			spa_log_warn(this->log, "timed out draining AAudio stream in %s",
					AAudio_convertStreamStateToText(state));
			return -ETIMEDOUT;
		}
		if (result != AAUDIO_OK) {
			spa_log_warn(this->log,
					"AAudioStream_waitForStateChange failed: %s",
					AAudio_convertResultToText(result));
			return -EIO;
		}
		state = next_state;
	}
	return 0;
}

static int start_aaudio_stream(struct impl *this)
{
	struct spa_io_clock *clock;
	aaudio_stream_state_t state;
	aaudio_result_t result;
	int res;

	if (this->stream == NULL && (res = open_aaudio_stream(this)) < 0)
		return res;
	state = AAudioStream_getState(this->stream);
	if (state == AAUDIO_STREAM_STATE_STARTED ||
			state == AAUDIO_STREAM_STATE_STARTING) {
		atomic_store_explicit(&this->active, true, memory_order_release);
		return set_graph_timer(this, true);
	}
	drain_semaphore(&this->drain_done);
	aaudio_ring_reset(&this->ring);
	atomic_store_explicit(&this->prefill_quantum_frames, 0, memory_order_relaxed);
	atomic_store_explicit(&this->ring_target_frames, 0, memory_order_relaxed);
	atomic_store_explicit(&this->ring_start_fill_frames, 0, memory_order_relaxed);
	atomic_store_explicit(&this->ring_low_water_frames, UINT32_MAX,
			memory_order_relaxed);
	atomic_store_explicit(&this->ring_high_water_frames, 0, memory_order_relaxed);
	atomic_store_explicit(&this->underrun_count, 0, memory_order_relaxed);
	atomic_store_explicit(&this->max_callback_frames, 0, memory_order_relaxed);
	atomic_store_explicit(&this->timer_cycle_count, 0, memory_order_relaxed);
	atomic_store_explicit(&this->timer_skipped_cycles, 0,
			memory_order_relaxed);
	atomic_store_explicit(&this->timer_invalid_config, 0,
			memory_order_relaxed);
	atomic_store_explicit(&this->timer_ready_errors, 0,
			memory_order_relaxed);
	clock = atomic_load_explicit(&this->clock, memory_order_acquire);
	if (clock != NULL) {
		clock->nsec = 0;
		clock->position = 0;
		clock->duration = 0;
		clock->delay = 0;
		clock->rate_diff = 1.0;
		clock->next_nsec = 0;
	}
	atomic_store_explicit(&this->drain_notified, false,
			memory_order_relaxed);
	atomic_store_explicit(&this->producer_state, PRODUCER_PREFILL,
			memory_order_release);
	atomic_store_explicit(&this->active, true, memory_order_release);
	result = AAudioStream_requestStart(this->stream);
	if (result != AAUDIO_OK) {
		atomic_store_explicit(&this->active, false, memory_order_release);
		atomic_store_explicit(&this->producer_state, PRODUCER_IDLE,
				memory_order_release);
		spa_log_error(this->log, "AAudioStream_requestStart failed: %s",
				AAudio_convertResultToText(result));
		return -EIO;
	}
	if ((res = set_graph_timer(this, true)) < 0) {
		atomic_store_explicit(&this->active, false, memory_order_release);
		atomic_store_explicit(&this->producer_state, PRODUCER_IDLE,
				memory_order_release);
		AAudioStream_requestStop(this->stream);
		spa_log_error(this->log, "failed to start AAudio graph timer: %s",
				spa_strerror(res));
		return res;
	}
	spa_log_info(this->log, "AAudio stream start requested");
	return 0;
}

static int stop_aaudio_stream(struct impl *this, bool close_stream)
{
	AAudioStream *stream = this->stream;
	aaudio_stream_state_t state;
	aaudio_result_t result;
	int wait_res = 0;
	int close_res = 0;
	int timer_res;
	uint32_t fill;
	uint64_t drain_timeout;

	timer_res = set_graph_timer(this, false);
	if (stream == NULL)
		return timer_res;
	drain_semaphore(&this->drain_done);
	atomic_store_explicit(&this->drain_notified, false,
			memory_order_relaxed);
	atomic_store_explicit(&this->producer_state, PRODUCER_DRAINING,
			memory_order_release);
	fill = aaudio_ring_fill_frames(&this->ring);
	if (fill == 0 && !atomic_exchange_explicit(&this->drain_notified, true,
			memory_order_acq_rel))
		sem_post(&this->drain_done);
	drain_timeout = frames_to_nsec(fill, this->actual_rate) +
			2 * SPA_NSEC_PER_SEC;
	drain_timeout = SPA_MIN(drain_timeout,
			(uint64_t)(3 * SPA_NSEC_PER_SEC));
	if (sem_wait_relative(&this->drain_done, drain_timeout) < 0) {
		spa_log_warn(this->log, "timed out draining %u AAudio ring frames",
				aaudio_ring_fill_frames(&this->ring));
		atomic_fetch_add_explicit(&this->drain_timeouts, 1,
				memory_order_relaxed);
		if (wait_res == 0)
			wait_res = -ETIMEDOUT;
	}
	atomic_store_explicit(&this->active, false, memory_order_release);

	state = AAudioStream_getState(stream);
	if (!stream_is_stopped(state) && state != AAUDIO_STREAM_STATE_STOPPING) {
		result = AAudioStream_requestStop(stream);
		if (result != AAUDIO_OK && result != AAUDIO_ERROR_INVALID_STATE) {
			spa_log_warn(this->log, "AAudioStream_requestStop failed: %s",
					AAudio_convertResultToText(result));
			wait_res = -EIO;
		}
		state = AAudioStream_getState(stream);
	}
	if (!stream_is_stopped(state)) {
		int res = wait_for_stream_stop(this, stream, state);

		if (wait_res == 0)
			wait_res = res;
	}
	aaudio_ring_reset(&this->ring);
	atomic_store_explicit(&this->producer_state, PRODUCER_IDLE,
			memory_order_release);
	spa_log_info(this->log, "AAudio xrun count: %d",
			AAudioStream_getXRunCount(stream));
	log_rt_stats(this);

	if (close_stream) {
		this->stream = NULL;
		result = AAudioStream_close(stream);
		if (result != AAUDIO_OK) {
			spa_log_warn(this->log, "AAudioStream_close failed: %s",
					AAudio_convertResultToText(result));
			close_res = -EIO;
		}
	}
	if (timer_res < 0)
		return timer_res;
	return wait_res != 0 ? wait_res : close_res;
}

static int do_control(struct spa_loop *loop, bool async, uint32_t seq,
		const void *data, size_t size, void *user_data)
{
	struct impl *this = user_data;
	const struct control_request *request = data;
	int res = 0;

	(void)loop;
	(void)async;
	(void)seq;
	if (size < sizeof(*request))
		return -EINVAL;
	if (atomic_load_explicit(&this->closing, memory_order_acquire)) {
		if (request->op == CONTROL_RECONNECT)
			atomic_store_explicit(&this->reconnect_pending, false,
					memory_order_release);
		return 0;
	}

	switch (request->op) {
	case CONTROL_START:
		if (atomic_load_explicit(&this->want_started,
				memory_order_acquire))
			res = start_aaudio_stream(this);
		break;
	case CONTROL_STOP_CLOSE:
		res = stop_aaudio_stream(this, !this->config.no_close);
		break;
	case CONTROL_RECONNECT:
		if (request->expected_stream != this->stream)
			break;
		spa_log_warn(this->log, "AAudio stream error %s; rebuilding",
				AAudio_convertResultToText(request->error));
		atomic_store_explicit(&this->active, false, memory_order_release);
		atomic_store_explicit(&this->producer_state, PRODUCER_IDLE,
				memory_order_release);
		set_graph_timer(this, false);
		this->stream = NULL;
		AAudioStream_close(request->expected_stream);
		res = open_aaudio_stream(this);
		if (res == 0 && atomic_load_explicit(&this->want_started,
				memory_order_acquire))
			res = start_aaudio_stream(this);
		break;
	default:
		res = -EINVAL;
		break;
	}
	if (request->op == CONTROL_RECONNECT)
		atomic_store_explicit(&this->reconnect_pending, false,
				memory_order_release);
	if (res < 0)
		spa_log_warn(this->log, "AAudio control operation %d failed: %s",
				request->op, spa_strerror(res));
	return res;
}

static int control_barrier(struct spa_loop *loop, bool async, uint32_t seq,
		const void *data, size_t size, void *user_data)
{
	(void)loop;
	(void)async;
	(void)seq;
	(void)data;
	(void)size;
	(void)user_data;
	return 0;
}

static void emit_node_info(struct impl *this, bool full)
{
	uint64_t old = full ? this->info.change_mask : 0;

	if (full)
		this->info.change_mask = this->info_all;
	if (this->info.change_mask != 0) {
		const struct spa_dict_item items[] = {
			{ SPA_KEY_NODE_DRIVER, "true" },
		};
		struct spa_dict props = SPA_DICT_INIT_ARRAY(items);

		this->info.props = &props;
		spa_node_emit_info(&this->hooks, &this->info);
		this->info.props = NULL;
		this->info.change_mask = old;
	}
}

static void emit_port_info(struct impl *this, bool full)
{
	struct port *port = &this->port;
	uint64_t old = full ? port->info.change_mask : 0;

	if (full)
		port->info.change_mask = port->info_all;
	if (port->info.change_mask != 0) {
		spa_node_emit_port_info(&this->hooks, SPA_DIRECTION_INPUT, 0,
				&port->info);
		port->info.change_mask = old;
	}
}

static int impl_node_add_listener(void *object, struct spa_hook *listener,
		const struct spa_node_events *events, void *data)
{
	struct impl *this = object;
	struct spa_hook_list save;

	spa_return_val_if_fail(this != NULL, -EINVAL);
	spa_return_val_if_fail(listener != NULL, -EINVAL);

	spa_hook_list_isolate(&this->hooks, &save, listener, events, data);
	emit_node_info(this, true);
	emit_port_info(this, true);
	spa_hook_list_join(&this->hooks, &save);
	return 0;
}

static int impl_node_set_callbacks(void *object,
		const struct spa_node_callbacks *callbacks, void *data)
{
	struct impl *this = object;

	spa_return_val_if_fail(this != NULL, -EINVAL);
	this->callbacks = SPA_CALLBACKS_INIT(callbacks, data);
	return 0;
}

static int impl_node_enum_params(void *object, int seq, uint32_t id,
		uint32_t start, uint32_t num, const struct spa_pod *filter)
{
	struct impl *this = object;
	struct spa_pod_builder builder = { 0 };
	struct spa_result_node_params result;
	struct spa_pod *param;
	uint8_t buffer[512];
	uint32_t count = 0;

	spa_return_val_if_fail(this != NULL, -EINVAL);
	spa_return_val_if_fail(num != 0, -EINVAL);

	result.id = id;
	result.next = start;
next:
	result.index = result.next++;
	spa_pod_builder_init(&builder, buffer, sizeof(buffer));

	if (id != SPA_PARAM_IO)
		return -ENOENT;
	switch (result.index) {
	case 0:
		param = spa_pod_builder_add_object(&builder,
				SPA_TYPE_OBJECT_ParamIO, id,
				SPA_PARAM_IO_id, SPA_POD_Id(SPA_IO_Clock),
				SPA_PARAM_IO_size,
				SPA_POD_Int(sizeof(struct spa_io_clock)));
		break;
	case 1:
		param = spa_pod_builder_add_object(&builder,
				SPA_TYPE_OBJECT_ParamIO, id,
				SPA_PARAM_IO_id, SPA_POD_Id(SPA_IO_Position),
				SPA_PARAM_IO_size,
				SPA_POD_Int(sizeof(struct spa_io_position)));
		break;
	default:
		return 0;
	}

	if (spa_pod_filter(&builder, &result.param, param, filter) < 0)
		goto next;
	spa_node_emit_result(&this->hooks, seq, 0,
			SPA_RESULT_TYPE_NODE_PARAMS, &result);
	if (++count != num)
		goto next;
	return 0;
}

static int impl_node_set_io(void *object, uint32_t id, void *data, size_t size)
{
	struct impl *this = object;
	int res;

	spa_return_val_if_fail(this != NULL, -EINVAL);

	switch (id) {
	case SPA_IO_Clock:
		if (data != NULL && size < sizeof(struct spa_io_clock))
			return -ENOSPC;
		atomic_store_explicit(&this->clock, data, memory_order_release);
		if (data != NULL)
			spa_scnprintf(((struct spa_io_clock *)data)->name,
					sizeof(((struct spa_io_clock *)data)->name), "clock.aaudio");
		break;
	case SPA_IO_Position:
		if (data != NULL && size < sizeof(struct spa_io_position))
			return -ENOSPC;
		atomic_store_explicit(&this->position, data, memory_order_release);
		break;
	default:
		return -ENOENT;
	}
	res = set_graph_timer(this, atomic_load_explicit(&this->active,
			memory_order_acquire));
	return res < 0 ? res : 0;
}

static int impl_node_send_command(void *object,
		const struct spa_command *command)
{
	struct impl *this = object;
	struct control_request request = { 0 };
	int res;

	spa_return_val_if_fail(this != NULL, -EINVAL);
	spa_return_val_if_fail(command != NULL, -EINVAL);

	switch (SPA_NODE_COMMAND_ID(command)) {
	case SPA_NODE_COMMAND_Start:
		if (!this->port.have_format || this->port.n_buffers == 0)
			return -EIO;
		atomic_store_explicit(&this->want_started, true,
				memory_order_release);
		request.op = CONTROL_START;
		return queue_control(this, &request);
	case SPA_NODE_COMMAND_Pause:
	case SPA_NODE_COMMAND_Suspend:
		atomic_store_explicit(&this->want_started, false,
				memory_order_release);
		request.op = CONTROL_STOP_CLOSE;
		res = queue_control(this, &request);
		if (res < 0) {
			atomic_store_explicit(&this->active, false,
					memory_order_release);
			atomic_store_explicit(&this->producer_state, PRODUCER_IDLE,
					memory_order_release);
		}
		return res;
	default:
		return -ENOTSUP;
	}
}

static void fill_raw_info(const struct aaudio_config *config,
		struct spa_audio_info_raw *raw)
{
	uint32_t i;

	*raw = SPA_AUDIO_INFO_RAW_INIT(
			.format = config->format,
			.rate = config->rate,
			.channels = config->channels);
	for (i = 0; i < config->channels; i++)
		raw->position[i] = config->position[i];
}

static int port_enum_format(struct impl *this, uint32_t index,
		struct spa_pod **param, struct spa_pod_builder *builder)
{
	struct spa_audio_info_raw raw;

	if (index > 0)
		return 0;
	fill_raw_info(&this->config, &raw);
	*param = spa_format_audio_raw_build(builder, SPA_PARAM_EnumFormat, &raw);
	return 1;
}

static int impl_node_port_enum_params(void *object, int seq,
		enum spa_direction direction, uint32_t port_id, uint32_t id,
		uint32_t start, uint32_t num, const struct spa_pod *filter)
{
	struct impl *this = object;
	struct port *port;
	struct spa_pod_builder builder = { 0 };
	struct spa_result_node_params result;
	struct spa_pod *param;
	uint8_t buffer[1024];
	uint32_t count = 0;
	int res;

	spa_return_val_if_fail(this != NULL, -EINVAL);
	spa_return_val_if_fail(num != 0, -EINVAL);
	spa_return_val_if_fail(CHECK_PORT(direction, port_id), -EINVAL);
	port = &this->port;

	result.id = id;
	result.next = start;
next:
	result.index = result.next++;
	spa_pod_builder_init(&builder, buffer, sizeof(buffer));

	switch (id) {
	case SPA_PARAM_EnumFormat:
		if ((res = port_enum_format(this, result.index,
					&param, &builder)) <= 0)
			return res;
		break;
	case SPA_PARAM_Format:
		if (!port->have_format)
			return -EIO;
		if (result.index > 0)
			return 0;
		param = spa_format_audio_raw_build(&builder, id,
				&port->current_format.info.raw);
		break;
	case SPA_PARAM_Buffers:
		if (!port->have_format)
			return -EIO;
		if (result.index > 0)
			return 0;
		param = spa_pod_builder_add_object(&builder,
				SPA_TYPE_OBJECT_ParamBuffers, id,
				SPA_PARAM_BUFFERS_buffers,
				SPA_POD_CHOICE_RANGE_Int(1, 1, MAX_BUFFERS),
				SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
				SPA_PARAM_BUFFERS_size,
				SPA_POD_CHOICE_RANGE_Int(
					(int32_t)SPA_MIN((uint64_t)INT32_MAX,
						(uint64_t)this->quantum_limit *
						port->frame_size),
					(int32_t)SPA_MIN((uint64_t)(16u * port->frame_size),
						(uint64_t)this->quantum_limit *
						port->frame_size), INT32_MAX),
				SPA_PARAM_BUFFERS_stride,
				SPA_POD_Int(port->frame_size));
		break;
	case SPA_PARAM_IO:
		if (result.index > 0)
			return 0;
		param = spa_pod_builder_add_object(&builder,
				SPA_TYPE_OBJECT_ParamIO, id,
				SPA_PARAM_IO_id, SPA_POD_Id(SPA_IO_Buffers),
				SPA_PARAM_IO_size,
				SPA_POD_Int(sizeof(struct spa_io_buffers)));
		break;
	case SPA_PARAM_Meta:
		if (result.index > 0)
			return 0;
		param = spa_pod_builder_add_object(&builder,
				SPA_TYPE_OBJECT_ParamMeta, id,
				SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header),
				SPA_PARAM_META_size,
				SPA_POD_Int(sizeof(struct spa_meta_header)));
		break;
	case SPA_PARAM_Latency:
		if (result.index > 1)
			return 0;
		param = spa_latency_build(&builder, id,
				&this->latency[result.index]);
		break;
	default:
		return -ENOENT;
	}

	if (spa_pod_filter(&builder, &result.param, param, filter) < 0)
		goto next;
	spa_node_emit_result(&this->hooks, seq, 0,
			SPA_RESULT_TYPE_NODE_PARAMS, &result);
	if (++count != num)
		goto next;
	return 0;
}

static void clear_buffers(struct port *port)
{
	port->n_buffers = 0;
}

static int port_set_format(struct impl *this, uint32_t flags,
		const struct spa_pod *format)
{
	struct port *port = &this->port;
	struct spa_audio_info info = { 0 };
	uint32_t i;
	int res;

	if (format == NULL) {
		if ((flags & SPA_NODE_PARAM_FLAG_TEST_ONLY) == 0) {
			port->have_format = false;
			clear_buffers(port);
		}
	} else {
		if ((res = spa_format_parse(format, &info.media_type,
				&info.media_subtype)) < 0)
			return res;
		if (info.media_type != SPA_MEDIA_TYPE_audio ||
				info.media_subtype != SPA_MEDIA_SUBTYPE_raw)
			return -EINVAL;
		if (spa_format_audio_raw_parse(format, &info.info.raw) < 0)
			return -EINVAL;
		if (info.info.raw.format != this->config.format ||
				info.info.raw.rate != this->config.rate ||
				info.info.raw.channels != this->config.channels)
			return -EINVAL;
		for (i = 0; i < this->config.channels; i++) {
			if (info.info.raw.position[i] != this->config.position[i])
				return -EINVAL;
		}
		if ((flags & SPA_NODE_PARAM_FLAG_TEST_ONLY) != 0)
			return 0;
		clear_buffers(port);
		port->current_format = info;
		port->frame_size = (this->config.format == SPA_AUDIO_FORMAT_S16_LE ?
				2u : 4u) * this->config.channels;
		port->have_format = true;
	}

	port->info.change_mask |= SPA_PORT_CHANGE_MASK_PARAMS;
	if (port->have_format) {
		port->info.change_mask |= SPA_PORT_CHANGE_MASK_RATE;
		port->info.rate = SPA_FRACTION(1,
				port->current_format.info.raw.rate);
		port->params[PORT_PARAM_FORMAT] = PARAM_INFO(
				SPA_PARAM_Format, SPA_PARAM_INFO_READWRITE);
		port->params[PORT_PARAM_BUFFERS] = PARAM_INFO(
				SPA_PARAM_Buffers, SPA_PARAM_INFO_READ);
	} else {
		port->params[PORT_PARAM_FORMAT] = PARAM_INFO(
				SPA_PARAM_Format, SPA_PARAM_INFO_WRITE);
		port->params[PORT_PARAM_BUFFERS] = PARAM_INFO(
				SPA_PARAM_Buffers, 0);
	}
	emit_port_info(this, false);
	return 0;
}

static int impl_node_port_set_param(void *object,
		enum spa_direction direction, uint32_t port_id, uint32_t id,
		uint32_t flags, const struct spa_pod *param)
{
	struct impl *this = object;

	spa_return_val_if_fail(this != NULL, -EINVAL);
	spa_return_val_if_fail(CHECK_PORT(direction, port_id), -EINVAL);
	if (id != SPA_PARAM_Format)
		return -ENOENT;
	return port_set_format(this, flags, param);
}

static int impl_node_port_use_buffers(void *object,
		enum spa_direction direction, uint32_t port_id, uint32_t flags,
		struct spa_buffer **buffers, uint32_t n_buffers)
{
	struct impl *this = object;
	struct port *port;
	uint32_t i;

	spa_return_val_if_fail(this != NULL, -EINVAL);
	spa_return_val_if_fail(CHECK_PORT(direction, port_id), -EINVAL);
	if ((flags & SPA_NODE_BUFFERS_FLAG_ALLOC) != 0)
		return -ENOTSUP;
	port = &this->port;
	clear_buffers(port);
	if (n_buffers > 0 && !port->have_format)
		return -EIO;
	if (n_buffers > MAX_BUFFERS)
		return -ENOSPC;
	if (n_buffers > 0 && buffers == NULL)
		return -EINVAL;

	for (i = 0; i < n_buffers; i++) {
		struct spa_buffer *buffer = buffers[i];

		if (buffer == NULL || buffer->n_datas == 0 ||
				buffer->datas[0].data == NULL ||
				buffer->datas[0].chunk == NULL)
			return -EINVAL;
		port->buffers[i].id = i;
		port->buffers[i].buffer = buffer;
	}
	port->n_buffers = n_buffers;
	return 0;
}

static int impl_node_port_set_io(void *object, enum spa_direction direction,
		uint32_t port_id, uint32_t id, void *data, size_t size)
{
	struct impl *this = object;

	spa_return_val_if_fail(this != NULL, -EINVAL);
	spa_return_val_if_fail(CHECK_PORT(direction, port_id), -EINVAL);
	if (id != SPA_IO_Buffers)
		return -ENOENT;
	if (data != NULL && size < sizeof(struct spa_io_buffers))
		return -ENOSPC;
	this->port.io = data;
	return 0;
}

static int impl_node_process(void *object)
{
	struct impl *this = object;
	struct spa_data *source;
	struct spa_chunk *chunk;
	struct spa_buffer *buffer;
	struct spa_io_buffers *io;
	int playback_state;
	uint32_t available;
	uint32_t free_frames;
	uint32_t frames;
	uint32_t available_frames;
	uint32_t offset;
	uint32_t written = 0;
	bool preserve_buffer = false;
	bool consumed_buffer = false;

	spa_return_val_if_fail(this != NULL, -EINVAL);
	atomic_fetch_add_explicit(&this->process_count, 1, memory_order_relaxed);
	playback_state = atomic_load_explicit(&this->producer_state,
			memory_order_acquire);
	if (playback_state != PRODUCER_PREFILL &&
			playback_state != PRODUCER_RUNNING) {
		atomic_fetch_add_explicit(&this->process_inactive, 1,
				memory_order_relaxed);
		io = this->port.io;
		if (io == NULL) {
			atomic_fetch_add_explicit(&this->process_no_io, 1,
					memory_order_relaxed);
			return SPA_STATUS_OK;
		}
		return io->status;
	}
	if ((io = this->port.io) == NULL) {
		atomic_fetch_add_explicit(&this->process_no_io, 1,
				memory_order_relaxed);
		goto done;
	}
	atomic_store_explicit(&this->last_io_status, io->status,
			memory_order_relaxed);
	if (io->status != SPA_STATUS_HAVE_DATA) {
		atomic_fetch_add_explicit(&this->process_not_have_data, 1,
				memory_order_relaxed);
		goto done;
	}
	atomic_fetch_add_explicit(&this->process_have_data, 1,
			memory_order_relaxed);
	if (io->buffer_id >= this->port.n_buffers) {
		atomic_fetch_add_explicit(&this->process_invalid_buffer, 1,
				memory_order_relaxed);
		goto done;
	}
	buffer = this->port.buffers[io->buffer_id].buffer;
	if (buffer == NULL || buffer->n_datas == 0) {
		atomic_fetch_add_explicit(&this->process_invalid_source, 1,
				memory_order_relaxed);
		goto done;
	}
	source = &buffer->datas[0];
	chunk = source->chunk;
	if (source->data == NULL || chunk == NULL ||
			chunk->offset >= source->maxsize) {
		atomic_fetch_add_explicit(&this->process_invalid_source, 1,
				memory_order_relaxed);
		goto done;
	}
	offset = chunk->offset;
	available = SPA_MIN(chunk->size, source->maxsize - offset);
	free_frames = aaudio_ring_free_frames(&this->ring);
	available_frames = available / this->frame_size;
	if (available_frames > free_frames) {
		preserve_buffer = true;
		goto done;
	}
	frames = available_frames;
	atomic_store_explicit(&this->last_chunk_size, chunk->size,
			memory_order_relaxed);
	atomic_store_explicit(&this->last_copied_frames, frames,
			memory_order_relaxed);
	if (frames > 0) {
		if (playback_state == PRODUCER_PREFILL) {
			struct spa_io_position *position = atomic_load_explicit(
					&this->position, memory_order_acquire);
			uint32_t quantum = frames;

			/* A rate-converting adapter supplies blocks in sink frames. */
			if (position != NULL && position->clock.rate.num == 1 &&
					position->clock.rate.denom == (uint32_t)this->actual_rate &&
					position->clock.duration <= this->quantum_limit)
				quantum = SPA_MAX(quantum, (uint32_t)position->clock.duration);
			atomic_store_explicit(&this->prefill_quantum_frames, quantum,
					memory_order_release);
		}
		written = aaudio_ring_write_frames(&this->ring,
				SPA_PTROFF(source->data, offset, void), frames);
		if (written != frames) {
			preserve_buffer = true;
			goto done;
		}
		atomic_fetch_add_explicit(&this->copied_frames, written,
				memory_order_relaxed);
		atomic_max_u32(&this->ring_high_water_frames,
				aaudio_ring_fill_frames(&this->ring));
	} else {
		atomic_fetch_add_explicit(&this->process_zero_frames, 1,
				memory_order_relaxed);
	}
	consumed_buffer = true;

done:
	if (preserve_buffer)
		return SPA_STATUS_HAVE_DATA;
	if (io != NULL && consumed_buffer)
		return aaudio_buffer_io_consumed(io);
	return io != NULL ? io->status : SPA_STATUS_OK;
}

static const struct spa_node_methods impl_node = {
	SPA_VERSION_NODE_METHODS,
	.add_listener = impl_node_add_listener,
	.set_callbacks = impl_node_set_callbacks,
	.enum_params = impl_node_enum_params,
	.set_io = impl_node_set_io,
	.send_command = impl_node_send_command,
	.port_enum_params = impl_node_port_enum_params,
	.port_set_param = impl_node_port_set_param,
	.port_use_buffers = impl_node_port_use_buffers,
	.port_set_io = impl_node_port_set_io,
	.process = impl_node_process,
};

static int impl_get_interface(struct spa_handle *handle, const char *type,
		void **interface)
{
	struct impl *this = (struct impl *)handle;

	spa_return_val_if_fail(handle != NULL, -EINVAL);
	spa_return_val_if_fail(interface != NULL, -EINVAL);
	if (!spa_streq(type, SPA_TYPE_INTERFACE_Node))
		return -ENOENT;
	*interface = &this->node;
	return 0;
}

static int do_remove_timer(struct spa_loop *loop, bool async, uint32_t seq,
		const void *data, size_t size, void *user_data)
{
	struct impl *this = user_data;

	(void)loop;
	(void)async;
	(void)seq;
	(void)data;
	(void)size;
	if (this->timer_source_added) {
		spa_loop_remove_source(this->data_loop, &this->timer_source);
		this->timer_source_added = false;
	}
	return 0;
}

static int impl_clear(struct spa_handle *handle)
{
	struct impl *this = (struct impl *)handle;

	spa_return_val_if_fail(handle != NULL, -EINVAL);
	atomic_store_explicit(&this->closing, true, memory_order_release);
	atomic_store_explicit(&this->want_started, false, memory_order_release);
	set_graph_timer(this, false);
	spa_loop_invoke(this->main_loop, control_barrier, SPA_ID_INVALID,
			NULL, 0, true, this);
	stop_aaudio_stream(this, !this->config.no_close);
	atomic_store_explicit(&this->active, false, memory_order_release);
	if (this->timer_source_added)
		spa_loop_locked(this->data_loop, do_remove_timer, SPA_ID_INVALID,
				NULL, 0, this);
	if (this->timer_source.fd >= 0) {
		spa_system_close(this->data_system, this->timer_source.fd);
		this->timer_source.fd = -1;
	}
	clear_producer_sync(this);
	return 0;
}

static size_t impl_get_size(const struct spa_handle_factory *factory,
		const struct spa_dict *params)
{
	(void)factory;
	(void)params;
	return sizeof(struct impl);
}

static int impl_init(const struct spa_handle_factory *factory,
		struct spa_handle *handle, const struct spa_dict *info,
		const struct spa_support *support, uint32_t n_support)
{
	struct impl *this;
	struct port *port;
	const char *value;
	char error[256];
	uint32_t limit;
	int res;

	spa_return_val_if_fail(factory != NULL, -EINVAL);
	spa_return_val_if_fail(handle != NULL, -EINVAL);

	this = (struct impl *)handle;
	memset(this, 0, sizeof(*this));
	this->timer_source.fd = -1;
	this->handle.get_interface = impl_get_interface;
	this->handle.clear = impl_clear;
	this->log = spa_support_find(support, n_support, SPA_TYPE_INTERFACE_Log);
	this->main_loop = spa_support_find(support, n_support, SPA_TYPE_INTERFACE_Loop);
	this->data_loop = spa_support_find(support, n_support,
			SPA_TYPE_INTERFACE_DataLoop);
	this->data_system = spa_support_find(support, n_support,
			SPA_TYPE_INTERFACE_DataSystem);
	spa_log_topic_init(this->log, &log_topic);
	if (this->main_loop == NULL) {
		spa_log_error(this->log, "a main loop is required");
		return -EINVAL;
	}
	if (this->data_loop == NULL) {
		spa_log_error(this->log, "a data loop is required");
		return -EINVAL;
	}
	if (this->data_system == NULL) {
		spa_log_error(this->log, "a data system is required");
		return -EINVAL;
	}
	if ((res = aaudio_api_init(error, sizeof(error))) < 0) {
		spa_log_error(this->log,
				"AAudio API initialization failed: %s", error);
		return res;
	}

	aaudio_config_init(&this->config);
	if ((res = aaudio_config_parse(&this->config, info,
			error, sizeof(error))) < 0) {
		spa_log_error(this->log, "%s", error);
		return res;
	}
	this->quantum_limit = DEFAULT_QUANTUM_LIMIT;
	if (info != NULL &&
			(value = spa_dict_lookup(info, "clock.quantum-limit")) != NULL) {
		if (!spa_atou32(value, &limit, 10) || limit == 0) {
			spa_log_error(this->log,
					"invalid clock.quantum-limit: %s", value);
			return -EINVAL;
		}
		this->quantum_limit = limit;
	}

	spa_hook_list_init(&this->hooks);
	this->node.iface = SPA_INTERFACE_INIT(SPA_TYPE_INTERFACE_Node,
			SPA_VERSION_NODE, &impl_node, this);
	this->info_all = SPA_NODE_CHANGE_MASK_FLAGS |
			SPA_NODE_CHANGE_MASK_PROPS | SPA_NODE_CHANGE_MASK_PARAMS;
	this->info = SPA_NODE_INFO_INIT();
	this->info.max_input_ports = 1;
	this->info.flags = SPA_NODE_FLAG_RT;
	this->params[0] = PARAM_INFO(SPA_PARAM_IO, SPA_PARAM_INFO_READ);
	this->info.params = this->params;
	this->info.n_params = SPA_N_ELEMENTS(this->params);

	this->latency[SPA_DIRECTION_INPUT] = SPA_LATENCY_INFO(
			SPA_DIRECTION_INPUT, .min_quantum = 1.0f,
			.max_quantum = 1.0f);
	this->latency[SPA_DIRECTION_OUTPUT] = SPA_LATENCY_INFO(
			SPA_DIRECTION_OUTPUT);

	port = &this->port;
	port->info_all = SPA_PORT_CHANGE_MASK_FLAGS |
			SPA_PORT_CHANGE_MASK_PARAMS;
	port->info = SPA_PORT_INFO_INIT();
	port->info.flags = SPA_PORT_FLAG_LIVE | SPA_PORT_FLAG_PHYSICAL |
			SPA_PORT_FLAG_TERMINAL;
	port->params[PORT_PARAM_ENUM_FORMAT] = PARAM_INFO(
			SPA_PARAM_EnumFormat, SPA_PARAM_INFO_READ);
	port->params[PORT_PARAM_FORMAT] = PARAM_INFO(
			SPA_PARAM_Format, SPA_PARAM_INFO_WRITE);
	port->params[PORT_PARAM_IO] = PARAM_INFO(
			SPA_PARAM_IO, SPA_PARAM_INFO_READ);
	port->params[PORT_PARAM_BUFFERS] = PARAM_INFO(SPA_PARAM_Buffers, 0);
	port->params[PORT_PARAM_META] = PARAM_INFO(
			SPA_PARAM_Meta, SPA_PARAM_INFO_READ);
	port->params[PORT_PARAM_LATENCY] = PARAM_INFO(
			SPA_PARAM_Latency, SPA_PARAM_INFO_READ);
	port->info.params = port->params;
	port->info.n_params = SPA_N_ELEMENTS(port->params);
	atomic_init(&this->closing, false);
	atomic_init(&this->active, false);
	atomic_init(&this->want_started, false);
	atomic_init(&this->reconnect_pending, false);
	atomic_init(&this->last_error, AAUDIO_OK);
	atomic_init(&this->callback_depth, 0);
	atomic_init(&this->max_callback_frames, 0);
	atomic_init(&this->callback_count, 0);
	atomic_init(&this->timer_cycle_count, 0);
	atomic_init(&this->timer_skipped_cycles, 0);
	atomic_init(&this->timer_invalid_config, 0);
	atomic_init(&this->timer_ready_errors, 0);
	atomic_init(&this->underrun_count, 0);
	atomic_init(&this->process_count, 0);
	atomic_init(&this->process_have_data, 0);
	atomic_init(&this->process_no_io, 0);
	atomic_init(&this->process_not_have_data, 0);
	atomic_init(&this->process_invalid_buffer, 0);
	atomic_init(&this->process_inactive, 0);
	atomic_init(&this->process_invalid_source, 0);
	atomic_init(&this->process_zero_frames, 0);
	atomic_init(&this->copied_frames, 0);
	atomic_init(&this->last_io_status, SPA_STATUS_OK);
	atomic_init(&this->last_chunk_size, 0);
	atomic_init(&this->last_copied_frames, 0);
	atomic_init(&this->producer_state, PRODUCER_IDLE);
	atomic_init(&this->drain_notified, false);
	atomic_init(&this->ring_high_water_frames, 0);
	atomic_init(&this->prefill_quantum_frames, 0);
	atomic_init(&this->ring_target_frames, 0);
	atomic_init(&this->ring_start_fill_frames, 0);
	atomic_init(&this->ring_low_water_frames, UINT32_MAX);
	atomic_init(&this->drain_timeouts, 0);
	atomic_init(&this->clock, NULL);
	atomic_init(&this->position, NULL);

	if ((res = init_producer_sync(this)) < 0) {
		spa_log_error(this->log, "failed to initialize AAudio sync: %s",
				spa_strerror(res));
		return res;
	}
	if ((res = open_aaudio_stream(this)) < 0) {
		clear_producer_sync(this);
		return res;
	}
	this->timer_source.func = graph_timer_event;
	this->timer_source.data = this;
	this->timer_source.fd = spa_system_timerfd_create(this->data_system,
			CLOCK_MONOTONIC, SPA_FD_CLOEXEC | SPA_FD_NONBLOCK);
	if (this->timer_source.fd < 0) {
		res = this->timer_source.fd;
		spa_log_error(this->log, "failed to create AAudio graph timer: %s",
				spa_strerror(res));
		goto timer_error;
	}
	this->timer_source.mask = SPA_IO_IN;
	this->timer_source.rmask = 0;
	if ((res = spa_loop_add_source(this->data_loop,
			&this->timer_source)) < 0) {
		spa_log_error(this->log, "failed to add AAudio graph timer: %s",
				spa_strerror(res));
		goto timer_error;
	}
	this->timer_source_added = true;

	spa_log_info(this->log, "initialized %s at %u Hz with %u channels",
			AAUDIO_SINK_FACTORY_NAME, this->config.rate,
			this->config.channels);
	return 0;

timer_error:
	if (this->timer_source.fd >= 0) {
		spa_system_close(this->data_system, this->timer_source.fd);
		this->timer_source.fd = -1;
	}
	if (this->stream != NULL) {
		AAudioStream_close(this->stream);
		this->stream = NULL;
	}
	clear_producer_sync(this);
	return res;
}

static const struct spa_interface_info impl_interfaces[] = {
	{ SPA_TYPE_INTERFACE_Node },
};

static int impl_enum_interface_info(const struct spa_handle_factory *factory,
		const struct spa_interface_info **info, uint32_t *index)
{
	spa_return_val_if_fail(factory != NULL, -EINVAL);
	spa_return_val_if_fail(info != NULL, -EINVAL);
	spa_return_val_if_fail(index != NULL, -EINVAL);
	if (*index >= SPA_N_ELEMENTS(impl_interfaces))
		return 0;
	*info = &impl_interfaces[(*index)++];
	return 1;
}

static const struct spa_dict_item factory_info_items[] = {
	{ SPA_KEY_FACTORY_AUTHOR, "pw-aaudio-sink contributors" },
	{ SPA_KEY_FACTORY_DESCRIPTION, "Play audio through Android AAudio" },
};

static const struct spa_dict factory_info =
	SPA_DICT_INIT_ARRAY(factory_info_items);

static const struct spa_handle_factory aaudio_sink_factory = {
	SPA_VERSION_HANDLE_FACTORY,
	AAUDIO_SINK_FACTORY_NAME,
	&factory_info,
	impl_get_size,
	impl_init,
	impl_enum_interface_info,
};

SPA_EXPORT
int spa_handle_factory_enum(const struct spa_handle_factory **factory,
		uint32_t *index)
{
	spa_return_val_if_fail(factory != NULL, -EINVAL);
	spa_return_val_if_fail(index != NULL, -EINVAL);
	if (*index > 0)
		return 0;
	*factory = &aaudio_sink_factory;
	(*index)++;
	return 1;
}
