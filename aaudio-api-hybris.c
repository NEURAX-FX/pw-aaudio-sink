/* SPDX-License-Identifier: LGPL-2.1-or-later */
#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include <hybris/common/dlfcn.h>

#define AAUDIO_API_IMPLEMENTATION
#include "aaudio-api.h"

#ifndef AAUDIO_API_TESTING
struct aaudio_cfi_ops {
	int (*enable)(void);
	int (*allow_target)(const void *target);
};
#endif

extern int hybris_cfi_enable(void);
extern int hybris_cfi_add_unchecked(const void *target);

static struct aaudio_api loaded_api;
static pthread_once_t init_once = PTHREAD_ONCE_INIT;
static int init_result = -EAGAIN;
static char init_error[256];
static int (*get_device_api_level_fn)(void);

static void *real_open(const char *filename, int flags)
{
	return hybris_dlopen(filename, flags);
}

static void *real_sym(void *handle, const char *name)
{
	return hybris_dlsym(handle, name);
}

static const char *real_error(void)
{
	const char *error = hybris_dlerror();

	return error != NULL ? error : "unknown libhybris loader error";
}

static int real_cfi_enable(void)
{
	return hybris_cfi_enable();
}

static int real_cfi_allow_target(const void *target)
{
	return hybris_cfi_add_unchecked(target);
}

static int load_with_ops(const struct aaudio_loader_ops *ops,
		struct aaudio_api *result, char *error, size_t error_size)
{
	struct aaudio_api candidate = { 0 };
	void *handle;

	if (ops == NULL || ops->open == NULL || ops->sym == NULL ||
			ops->error == NULL || result == NULL)
		return -EINVAL;
	memset(result, 0, sizeof(*result));

	handle = ops->open("libaaudio.so", RTLD_NOW | RTLD_LOCAL);
	if (handle == NULL)
		handle = ops->open("/system/lib64/libaaudio.so",
				RTLD_NOW | RTLD_LOCAL);
	if (handle == NULL) {
		if (error != NULL && error_size > 0)
			snprintf(error, error_size, "cannot load libaaudio.so: %s",
					ops->error());
		return -ENOENT;
	}

#define AAUDIO_API_LOAD(name) do { \
		void *symbol = ops->sym(handle, #name); \
		_Static_assert(sizeof(candidate.name) == sizeof(symbol), \
				"function pointer size mismatch"); \
		if (symbol == NULL) { \
			if (error != NULL && error_size > 0) \
				snprintf(error, error_size, "missing AAudio symbol %s: %s", \
						#name, ops->error()); \
			return -ENOENT; \
		} \
		memcpy(&candidate.name, &symbol, sizeof(symbol)); \
	} while (0);
	AAUDIO_API_SYMBOLS(AAUDIO_API_LOAD)
#undef AAUDIO_API_LOAD

	*result = candidate;
	if (error != NULL && error_size > 0)
		error[0] = '\0';
	return 0;
}

static int initialize_with_ops(const struct aaudio_cfi_ops *cfi,
		const struct aaudio_loader_ops *loader, struct aaudio_api *result,
		char *error, size_t error_size)
{
	int cfi_result;

	if (result != NULL)
		memset(result, 0, sizeof(*result));
	if (cfi == NULL || cfi->enable == NULL || loader == NULL || result == NULL)
		return -EINVAL;

	cfi_result = cfi->enable();
	if (cfi_result < 0) {
		if (error != NULL && error_size > 0)
			snprintf(error, error_size,
					"libhybris CFI opt-in unavailable: %d", cfi_result);
		return cfi_result;
	}

	return load_with_ops(loader, result, error, error_size);
}

static int allow_callback_with_ops(const struct aaudio_cfi_ops *cfi,
		uintptr_t callback, char *error, size_t error_size)
{
	int cfi_result;

	if (cfi == NULL || cfi->allow_target == NULL || callback == 0)
		cfi_result = -EINVAL;
	else
		cfi_result = cfi->allow_target((const void *)callback);
	if (cfi_result < 0) {
		if (error != NULL && error_size > 0)
			snprintf(error, error_size,
					"cannot register host callback with Android CFI: %d",
					cfi_result);
		return cfi_result;
	}
	if (error != NULL && error_size > 0)
		error[0] = '\0';
	return 0;
}

#ifdef AAUDIO_API_TESTING
int aaudio_api_load_with_ops(const struct aaudio_loader_ops *ops,
		struct aaudio_api *result, char *error, size_t error_size)
{
	return load_with_ops(ops, result, error, error_size);
}

int aaudio_api_initialize_with_ops(const struct aaudio_cfi_ops *cfi,
		const struct aaudio_loader_ops *loader, struct aaudio_api *result,
		char *error, size_t error_size)
{
	return initialize_with_ops(cfi, loader, result, error, error_size);
}

int aaudio_api_allow_callback_with_ops(const struct aaudio_cfi_ops *cfi,
		uintptr_t callback, char *error, size_t error_size)
{
	return allow_callback_with_ops(cfi, callback, error, error_size);
}
#endif

static void initialize_api(void)
{
	const struct aaudio_cfi_ops cfi = {
		.enable = real_cfi_enable,
		.allow_target = real_cfi_allow_target,
	};
	const struct aaudio_loader_ops ops = {
		.open = real_open,
		.sym = real_sym,
		.error = real_error,
	};

#ifdef AAUDIO_HYBRIS_ENABLE_CFI
	init_result = initialize_with_ops(&cfi, &ops, &loaded_api,
			init_error, sizeof(init_error));
#else
	init_result = load_with_ops(&ops, &loaded_api,
			init_error, sizeof(init_error));
#endif
	if (init_result == 0) {
		void *libc_handle = real_open("libc.so", RTLD_NOW | RTLD_LOCAL);
		void *symbol = libc_handle != NULL ?
			real_sym(libc_handle, "android_get_device_api_level") : NULL;

		if (symbol == NULL) {
			snprintf(init_error, sizeof(init_error),
					"missing android_get_device_api_level: %s", real_error());
			init_result = -ENOENT;
		} else {
			_Static_assert(sizeof(get_device_api_level_fn) == sizeof(symbol),
					"function pointer size mismatch");
			memcpy(&get_device_api_level_fn, &symbol, sizeof(symbol));
		}
	}
}

int aaudio_api_init(char *error, size_t error_size)
{
	pthread_once(&init_once, initialize_api);
	if (error != NULL && error_size > 0) {
		if (init_result < 0)
			snprintf(error, error_size, "%s", init_error);
		else
			error[0] = '\0';
	}
	return init_result;
}

int aaudio_api_allow_callback(uintptr_t callback, char *error, size_t error_size)
{
	const struct aaudio_cfi_ops cfi = {
		.enable = real_cfi_enable,
		.allow_target = real_cfi_allow_target,
	};

	return allow_callback_with_ops(&cfi, callback, error, error_size);
}

int aaudio_api_get_device_api_level(void)
{
	return get_device_api_level_fn != NULL ? get_device_api_level_fn() : -1;
}

const struct aaudio_api *aaudio_api_get(void)
{
	return init_result == 0 ? &loaded_api : NULL;
}
