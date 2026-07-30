/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <android/api-level.h>

#include "aaudio-api.h"

int aaudio_api_init(char *error, size_t error_size)
{
	if (error != NULL && error_size > 0)
		error[0] = '\0';
	return 0;
}

int aaudio_api_allow_callback(uintptr_t callback, char *error, size_t error_size)
{
	(void)callback;
	if (error != NULL && error_size > 0)
		error[0] = '\0';
	return 0;
}

int aaudio_api_get_device_api_level(void)
{
	return android_get_device_api_level();
}
