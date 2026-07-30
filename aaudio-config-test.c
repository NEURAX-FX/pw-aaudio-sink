/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <spa/node/keys.h>

#include "aaudio-config.h"

static void test_defaults(void)
{
	struct aaudio_config config;

	aaudio_config_init(&config);
	assert(config.format == SPA_AUDIO_FORMAT_S16_LE);
	assert(config.aaudio_format == AAUDIO_FORMAT_PCM_I16);
	assert(config.rate == 48000);
	assert(config.channels == 2);
	assert(config.position[0] == SPA_AUDIO_CHANNEL_FL);
	assert(config.position[1] == SPA_AUDIO_CHANNEL_FR);
	assert(config.performance_mode == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
	assert(config.sharing_mode == AAUDIO_SHARING_MODE_SHARED);
	assert(config.buffer_capacity == 0);
	assert(config.frames_per_callback == 0);
	assert(config.session_id == AAUDIO_SESSION_ID_ALLOCATE);
	assert(config.latency_ms == -1);
	assert(config.no_close == false);
}

static void test_complete_valid_config(void)
{
	const struct spa_dict_item items[] = {
		{ SPA_KEY_NODE_NAME, "ignored-by-aaudio-parser" },
		{ SPA_KEY_AUDIO_FORMAT, "F32LE" },
		{ SPA_KEY_AUDIO_RATE, "44100" },
		{ SPA_KEY_AUDIO_CHANNELS, "1" },
		{ SPA_KEY_AUDIO_POSITION, "[ MONO ]" },
		{ "aaudio.performance-mode", "low-latency" },
		{ "aaudio.sharing-mode", "exclusive" },
		{ "aaudio.buffer-capacity", "4096" },
		{ "aaudio.frames-per-callback", "1024" },
		{ "aaudio.session-id", "73" },
		{ "aaudio.latency-ms", "27" },
		{ "aaudio.no-close-hack", "true" },
	};
	const struct spa_dict dict = SPA_DICT_INIT_ARRAY(items);
	struct aaudio_config config;
	char error[256] = "";

	aaudio_config_init(&config);
	assert(aaudio_config_parse(&config, &dict, error, sizeof(error)) == 0);
	assert(config.format == SPA_AUDIO_FORMAT_F32_LE);
	assert(config.aaudio_format == AAUDIO_FORMAT_PCM_FLOAT);
	assert(config.rate == 44100);
	assert(config.channels == 1);
	assert(config.position[0] == SPA_AUDIO_CHANNEL_MONO);
	assert(config.performance_mode == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
	assert(config.sharing_mode == AAUDIO_SHARING_MODE_EXCLUSIVE);
	assert(config.buffer_capacity == 4096);
	assert(config.frames_per_callback == 1024);
	assert(config.session_id == 73);
	assert(config.latency_ms == 27);
	assert(config.no_close == true);
}

static void test_mode_names(void)
{
	assert(strcmp(aaudio_performance_mode_name(AAUDIO_PERFORMANCE_MODE_NONE),
			"none") == 0);
	assert(strcmp(aaudio_performance_mode_name(
			AAUDIO_PERFORMANCE_MODE_POWER_SAVING), "power-saving") == 0);
	assert(strcmp(aaudio_performance_mode_name(
			AAUDIO_PERFORMANCE_MODE_LOW_LATENCY), "low-latency") == 0);
	assert(strcmp(aaudio_performance_mode_name(INT32_MAX), "unknown") == 0);
	assert(strcmp(aaudio_sharing_mode_name(AAUDIO_SHARING_MODE_SHARED),
			"shared") == 0);
	assert(strcmp(aaudio_sharing_mode_name(AAUDIO_SHARING_MODE_EXCLUSIVE),
			"exclusive") == 0);
	assert(strcmp(aaudio_sharing_mode_name(INT32_MAX), "unknown") == 0);
}

static void expect_invalid(const char *key, const char *value)
{
	const struct spa_dict_item items[] = { { key, value } };
	const struct spa_dict dict = SPA_DICT_INIT_ARRAY(items);
	struct aaudio_config config;
	char error[256] = "";

	aaudio_config_init(&config);
	assert(aaudio_config_parse(&config, &dict, error, sizeof(error)) < 0);
	assert(error[0] != '\0');
}

int main(void)
{
	test_defaults();
	test_complete_valid_config();
	test_mode_names();
	expect_invalid(SPA_KEY_AUDIO_FORMAT, "S24LE");
	expect_invalid(SPA_KEY_AUDIO_RATE, "0");
	expect_invalid(SPA_KEY_AUDIO_RATE, "-1");
	expect_invalid(SPA_KEY_AUDIO_RATE, "2147483648");
	expect_invalid(SPA_KEY_AUDIO_CHANNELS, "0");
	expect_invalid(SPA_KEY_AUDIO_CHANNELS, "65");
	expect_invalid(SPA_KEY_AUDIO_POSITION, "[ MONO ]");
	expect_invalid("aaudio.performance-mode", "fast");
	expect_invalid("aaudio.sharing-mode", "private");
	expect_invalid("aaudio.buffer-capacity", "-1");
	expect_invalid("aaudio.frames-per-callback", "-1");
	expect_invalid("aaudio.session-id", "0");
	expect_invalid("aaudio.session-id", "abc");
	expect_invalid("aaudio.latency-ms", "-1");
	expect_invalid("aaudio.no-close-hack", "maybe");
	puts("aaudio-config-test: PASS");
	return 0;
}
