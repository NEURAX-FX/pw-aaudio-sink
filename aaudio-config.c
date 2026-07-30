/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <errno.h>
#include <stdarg.h>
#include <string.h>

#include <spa/param/audio/raw-json.h>
#include <spa/utils/string.h>

#include "aaudio-config.h"

static int config_error(char *error, size_t error_size, int code,
		const char *format, ...)
{
	va_list args;

	if (error != NULL && error_size > 0) {
		va_start(args, format);
		spa_vscnprintf(error, error_size, format, args);
		va_end(args);
	}
	return code;
}

static int parse_positive_u32(const char *key, const char *value,
		uint32_t maximum, uint32_t *result, char *error, size_t error_size)
{
	uint32_t parsed;

	if (!spa_atou32(value, &parsed, 10))
		return config_error(error, error_size, -EINVAL,
				"invalid %s value: %s", key, value);
	if (parsed == 0 || parsed > maximum)
		return config_error(error, error_size, -ERANGE,
				"%s is outside 1..%u: %s", key, maximum, value);
	*result = parsed;
	return 0;
}

static int parse_nonnegative_i32(const char *key, const char *value,
		int32_t *result, char *error, size_t error_size)
{
	int32_t parsed;

	if (!spa_atoi32(value, &parsed, 10))
		return config_error(error, error_size, -EINVAL,
				"invalid %s value: %s", key, value);
	if (parsed < 0)
		return config_error(error, error_size, -ERANGE,
				"%s must not be negative: %s", key, value);
	*result = parsed;
	return 0;
}

static int parse_bool(const char *key, const char *value, bool *result,
		char *error, size_t error_size)
{
	if (spa_streq(value, "true") || spa_streq(value, "yes") ||
			spa_streq(value, "1")) {
		*result = true;
		return 0;
	}
	if (spa_streq(value, "false") || spa_streq(value, "no") ||
			spa_streq(value, "0")) {
		*result = false;
		return 0;
	}
	return config_error(error, error_size, -EINVAL,
			"invalid %s value: %s", key, value);
}

static void set_default_positions(struct aaudio_config *config)
{
	uint32_t i;

	for (i = 0; i < SPA_AUDIO_MAX_CHANNELS; i++)
		config->position[i] = SPA_AUDIO_CHANNEL_UNKNOWN;
	if (config->channels == 1) {
		config->position[0] = SPA_AUDIO_CHANNEL_MONO;
	} else if (config->channels == 2) {
		config->position[0] = SPA_AUDIO_CHANNEL_FL;
		config->position[1] = SPA_AUDIO_CHANNEL_FR;
	}
}

void aaudio_config_init(struct aaudio_config *config)
{
	*config = (struct aaudio_config) {
		.format = SPA_AUDIO_FORMAT_S16_LE,
		.aaudio_format = AAUDIO_FORMAT_PCM_I16,
		.rate = 48000,
		.channels = 2,
		.performance_mode = AAUDIO_PERFORMANCE_MODE_LOW_LATENCY,
		.sharing_mode = AAUDIO_SHARING_MODE_SHARED,
		.buffer_capacity = 0,
		.frames_per_callback = 0,
		.session_id = AAUDIO_SESSION_ID_ALLOCATE,
		.latency_ms = -1,
		.no_close = false,
	};
	set_default_positions(config);
}

int aaudio_config_parse(struct aaudio_config *config,
		const struct spa_dict *info, char *error, size_t error_size)
{
	struct aaudio_config parsed = *config;
	const char *value;
	uint32_t position[SPA_AUDIO_MAX_CHANNELS];
	uint32_t n_position = 0;
	bool have_position = false;
	int32_t number;
	uint32_t i;
	int res;

	if (error != NULL && error_size > 0)
		error[0] = '\0';
	if (info == NULL)
		return 0;

	if ((value = spa_dict_lookup(info, SPA_KEY_AUDIO_FORMAT)) != NULL) {
		if (spa_streq(value, "S16LE")) {
			parsed.format = SPA_AUDIO_FORMAT_S16_LE;
			parsed.aaudio_format = AAUDIO_FORMAT_PCM_I16;
		} else if (spa_streq(value, "F32LE")) {
			parsed.format = SPA_AUDIO_FORMAT_F32_LE;
			parsed.aaudio_format = AAUDIO_FORMAT_PCM_FLOAT;
		} else {
			return config_error(error, error_size, -EINVAL,
					"unsupported audio.format: %s", value);
		}
	}
	if ((value = spa_dict_lookup(info, SPA_KEY_AUDIO_RATE)) != NULL &&
			(res = parse_positive_u32(SPA_KEY_AUDIO_RATE, value, INT32_MAX,
					&parsed.rate, error, error_size)) < 0)
		return res;
	if ((value = spa_dict_lookup(info, SPA_KEY_AUDIO_CHANNELS)) != NULL &&
			(res = parse_positive_u32(SPA_KEY_AUDIO_CHANNELS, value,
					SPA_AUDIO_MAX_CHANNELS, &parsed.channels,
					error, error_size)) < 0)
		return res;

	if ((value = spa_dict_lookup(info, SPA_KEY_AUDIO_POSITION)) != NULL) {
		memset(position, 0, sizeof(position));
		if (spa_audio_parse_position(value, strlen(value), position,
				&n_position) <= 0)
			return config_error(error, error_size, -EINVAL,
					"invalid audio.position: %s", value);
		have_position = true;
	}
	if (have_position) {
		if (n_position != parsed.channels)
			return config_error(error, error_size, -EINVAL,
					"audio.position has %u channels, expected %u",
					n_position, parsed.channels);
		for (i = 0; i < n_position; i++)
			parsed.position[i] = (enum spa_audio_channel)position[i];
	} else {
		set_default_positions(&parsed);
	}

	if ((value = spa_dict_lookup(info, "aaudio.performance-mode")) != NULL) {
		if (spa_streq(value, "none"))
			parsed.performance_mode = AAUDIO_PERFORMANCE_MODE_NONE;
		else if (spa_streq(value, "power-saving"))
			parsed.performance_mode = AAUDIO_PERFORMANCE_MODE_POWER_SAVING;
		else if (spa_streq(value, "low-latency"))
			parsed.performance_mode = AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
		else
			return config_error(error, error_size, -EINVAL,
					"invalid aaudio.performance-mode: %s", value);
	}
	if ((value = spa_dict_lookup(info, "aaudio.sharing-mode")) != NULL) {
		if (spa_streq(value, "shared"))
			parsed.sharing_mode = AAUDIO_SHARING_MODE_SHARED;
		else if (spa_streq(value, "exclusive"))
			parsed.sharing_mode = AAUDIO_SHARING_MODE_EXCLUSIVE;
		else
			return config_error(error, error_size, -EINVAL,
					"invalid aaudio.sharing-mode: %s", value);
	}
	if ((value = spa_dict_lookup(info, "aaudio.buffer-capacity")) != NULL &&
			(res = parse_nonnegative_i32("aaudio.buffer-capacity", value,
					&parsed.buffer_capacity, error, error_size)) < 0)
		return res;
	if ((value = spa_dict_lookup(info, "aaudio.frames-per-callback")) != NULL &&
			(res = parse_nonnegative_i32("aaudio.frames-per-callback", value,
					&parsed.frames_per_callback, error, error_size)) < 0)
		return res;
	if ((value = spa_dict_lookup(info, "aaudio.session-id")) != NULL) {
		if (spa_streq(value, "none")) {
			parsed.session_id = AAUDIO_SESSION_ID_NONE;
		} else if (spa_streq(value, "allocate")) {
			parsed.session_id = AAUDIO_SESSION_ID_ALLOCATE;
		} else {
			if (!spa_atoi32(value, &number, 10) || number <= 0)
				return config_error(error, error_size, -EINVAL,
						"invalid aaudio.session-id: %s", value);
			parsed.session_id = number;
		}
	}
	if ((value = spa_dict_lookup(info, "aaudio.latency-ms")) != NULL &&
			(res = parse_nonnegative_i32("aaudio.latency-ms", value,
					&parsed.latency_ms, error, error_size)) < 0)
		return res;
	if ((value = spa_dict_lookup(info, "aaudio.no-close-hack")) != NULL &&
			(res = parse_bool("aaudio.no-close-hack", value,
					&parsed.no_close, error, error_size)) < 0)
		return res;

	*config = parsed;
	return 0;
}

const char *aaudio_performance_mode_name(aaudio_performance_mode_t mode)
{
	switch (mode) {
	case AAUDIO_PERFORMANCE_MODE_NONE:
		return "none";
	case AAUDIO_PERFORMANCE_MODE_POWER_SAVING:
		return "power-saving";
	case AAUDIO_PERFORMANCE_MODE_LOW_LATENCY:
		return "low-latency";
	default:
		return "unknown";
	}
}

const char *aaudio_sharing_mode_name(aaudio_sharing_mode_t mode)
{
	switch (mode) {
	case AAUDIO_SHARING_MODE_SHARED:
		return "shared";
	case AAUDIO_SHARING_MODE_EXCLUSIVE:
		return "exclusive";
	default:
		return "unknown";
	}
}
