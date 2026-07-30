/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define AAUDIO_API_IMPLEMENTATION
#include "aaudio-api.h"

enum test_event {
	EVENT_ENABLE = 1,
	EVENT_OPEN,
	EVENT_SYMBOL,
	EVENT_ALLOW_TARGET,
};

static const char *missing_symbol;
static int enable_result;
static const void *allowed_target;
static enum test_event events[128];
static size_t event_count;

static void record_event(enum test_event event)
{
	assert(event_count < sizeof(events) / sizeof(events[0]));
	events[event_count++] = event;
}

static void reset_events(void)
{
	event_count = 0;
	allowed_target = NULL;
}

static int fake_enable(void)
{
	record_event(EVENT_ENABLE);
	return enable_result;
}

static int fake_allow_target(const void *target)
{
	record_event(EVENT_ALLOW_TARGET);
	allowed_target = target;
	return 0;
}

static void *fake_open(const char *filename, int flags)
{
	(void)filename;
	(void)flags;
	record_event(EVENT_OPEN);
	return (void *)(uintptr_t)1;
}

static void *fake_sym(void *handle, const char *name)
{
	(void)handle;
	record_event(EVENT_SYMBOL);
	if (missing_symbol != NULL && strcmp(name, missing_symbol) == 0)
		return NULL;
	return (void *)(uintptr_t)1;
}

static const char *fake_error(void)
{
	return "fake loader error";
}

int main(void)
{
	const struct aaudio_cfi_ops cfi = {
		.enable = fake_enable,
		.allow_target = fake_allow_target,
	};
	const struct aaudio_loader_ops ops = {
		.open = fake_open,
		.sym = fake_sym,
		.error = fake_error,
	};
	struct aaudio_api api;
	const struct aaudio_api empty_api = { 0 };
	char error[256];
	int res;

	reset_events();
	memset(&api, 0xa5, sizeof(api));
	missing_symbol = "AAudioStream_requestStart";
	res = aaudio_api_load_with_ops(&ops, &api, error, sizeof(error));
	assert(res == -ENOENT);
	assert(strstr(error, missing_symbol) != NULL);
	assert(api.AAudioStream_requestStart == NULL);

	reset_events();
	memset(&api, 0, sizeof(api));
	missing_symbol = NULL;
	enable_result = 0;
	res = aaudio_api_initialize_with_ops(&cfi, &ops, &api,
			error, sizeof(error));
	assert(res == 0);
	assert(event_count > 2);
	assert(events[0] == EVENT_ENABLE);
	assert(events[1] == EVENT_OPEN);
	assert(events[2] == EVENT_SYMBOL);
#define AAUDIO_API_ASSERT_LOADED(name) assert(api.name != NULL);
	AAUDIO_API_SYMBOLS(AAUDIO_API_ASSERT_LOADED)
#undef AAUDIO_API_ASSERT_LOADED

	reset_events();
	res = aaudio_api_allow_callback_with_ops(&cfi, (uintptr_t)fake_open,
			error, sizeof(error));
	assert(res == 0);
	assert(event_count == 1);
	assert(events[0] == EVENT_ALLOW_TARGET);
	assert(allowed_target == (const void *)(uintptr_t)fake_open);

	reset_events();
	memset(&api, 0xa5, sizeof(api));
	enable_result = -ENOSYS;
	res = aaudio_api_initialize_with_ops(&cfi, &ops, &api,
			error, sizeof(error));
	assert(res == -ENOSYS);
	assert(event_count == 1);
	assert(events[0] == EVENT_ENABLE);
	assert(memcmp(&api, &empty_api, sizeof(api)) == 0);
	assert(strstr(error, "CFI opt-in unavailable") != NULL);

	puts("aaudio-api-hybris-test: PASS");
	return 0;
}
