/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef AAUDIO_CONFIG_H
#define AAUDIO_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aaudio-api.h"

#include <spa/param/audio/raw.h>
#include <spa/utils/dict.h>

struct aaudio_config {
	enum spa_audio_format format;
	aaudio_format_t aaudio_format;
	uint32_t rate;
	uint32_t channels;
	enum spa_audio_channel position[SPA_AUDIO_MAX_CHANNELS];
	aaudio_performance_mode_t performance_mode;
	aaudio_sharing_mode_t sharing_mode;
	int32_t buffer_capacity;
	int32_t frames_per_callback;
	aaudio_session_id_t session_id;
	int32_t latency_ms;
	bool no_close;
};

void aaudio_config_init(struct aaudio_config *config);
int aaudio_config_parse(struct aaudio_config *config,
		const struct spa_dict *info, char *error, size_t error_size);
const char *aaudio_performance_mode_name(aaudio_performance_mode_t mode);
const char *aaudio_sharing_mode_name(aaudio_sharing_mode_t mode);

#endif
