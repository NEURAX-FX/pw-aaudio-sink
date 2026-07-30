/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef AAUDIO_API_H
#define AAUDIO_API_H

#include <stddef.h>

#ifndef _Nonnull
#define _Nonnull
#define AAUDIO_API_UNDEF_NONNULL
#endif
#ifndef _Nullable
#define _Nullable
#define AAUDIO_API_UNDEF_NULLABLE
#endif
#ifndef _Null_unspecified
#define _Null_unspecified
#define AAUDIO_API_UNDEF_NULL_UNSPECIFIED
#endif
#ifdef __INTRODUCED_IN
#undef __INTRODUCED_IN
#endif
#define __INTRODUCED_IN(api_level)

#include <aaudio/AAudio.h>

#ifdef AAUDIO_API_UNDEF_NONNULL
#undef _Nonnull
#undef AAUDIO_API_UNDEF_NONNULL
#endif
#ifdef AAUDIO_API_UNDEF_NULLABLE
#undef _Nullable
#undef AAUDIO_API_UNDEF_NULLABLE
#endif
#ifdef AAUDIO_API_UNDEF_NULL_UNSPECIFIED
#undef _Null_unspecified
#undef AAUDIO_API_UNDEF_NULL_UNSPECIFIED
#endif

#define AAUDIO_API_SYMBOLS(X) \
	X(AAudio_convertResultToText) \
	X(AAudio_convertStreamStateToText) \
	X(AAudio_createStreamBuilder) \
	X(AAudioStreamBuilder_delete) \
	X(AAudioStreamBuilder_openStream) \
	X(AAudioStreamBuilder_setBufferCapacityInFrames) \
	X(AAudioStreamBuilder_setChannelCount) \
	X(AAudioStreamBuilder_setContentType) \
	X(AAudioStreamBuilder_setDataCallback) \
	X(AAudioStreamBuilder_setDirection) \
	X(AAudioStreamBuilder_setErrorCallback) \
	X(AAudioStreamBuilder_setFormat) \
	X(AAudioStreamBuilder_setFramesPerDataCallback) \
	X(AAudioStreamBuilder_setPerformanceMode) \
	X(AAudioStreamBuilder_setSampleRate) \
	X(AAudioStreamBuilder_setSessionId) \
	X(AAudioStreamBuilder_setSharingMode) \
	X(AAudioStreamBuilder_setUsage) \
	X(AAudioStream_close) \
	X(AAudioStream_getBufferCapacityInFrames) \
	X(AAudioStream_getBufferSizeInFrames) \
	X(AAudioStream_getChannelCount) \
	X(AAudioStream_getDeviceId) \
	X(AAudioStream_getFormat) \
	X(AAudioStream_getFramesPerBurst) \
	X(AAudioStream_getFramesPerDataCallback) \
	X(AAudioStream_getPerformanceMode) \
	X(AAudioStream_getSampleRate) \
	X(AAudioStream_getSessionId) \
	X(AAudioStream_getSharingMode) \
	X(AAudioStream_getState) \
	X(AAudioStream_getXRunCount) \
	X(AAudioStream_requestStart) \
	X(AAudioStream_requestStop) \
	X(AAudioStream_waitForStateChange)

int aaudio_api_init(char *error, size_t error_size);
int aaudio_api_allow_callback(uintptr_t callback, char *error, size_t error_size);
int aaudio_api_get_device_api_level(void);

#ifdef AAUDIO_BACKEND_HYBRIS

struct aaudio_api {
#define AAUDIO_API_MEMBER(name) __typeof__(name) *name;
	AAUDIO_API_SYMBOLS(AAUDIO_API_MEMBER)
#undef AAUDIO_API_MEMBER
};

const struct aaudio_api *aaudio_api_get(void);

struct aaudio_loader_ops {
	void *(*open)(const char *filename, int flags);
	void *(*sym)(void *handle, const char *name);
	const char *(*error)(void);
};

#ifdef AAUDIO_API_TESTING
struct aaudio_cfi_ops {
	int (*enable)(void);
	int (*allow_target)(const void *target);
};

int aaudio_api_load_with_ops(const struct aaudio_loader_ops *ops,
		struct aaudio_api *result, char *error, size_t error_size);
int aaudio_api_initialize_with_ops(const struct aaudio_cfi_ops *cfi,
		const struct aaudio_loader_ops *loader, struct aaudio_api *result,
		char *error, size_t error_size);
int aaudio_api_allow_callback_with_ops(const struct aaudio_cfi_ops *cfi,
		uintptr_t callback, char *error, size_t error_size);
#endif

#ifndef AAUDIO_API_IMPLEMENTATION
#define AAudio_convertResultToText (aaudio_api_get()->AAudio_convertResultToText)
#define AAudio_convertStreamStateToText (aaudio_api_get()->AAudio_convertStreamStateToText)
#define AAudio_createStreamBuilder (aaudio_api_get()->AAudio_createStreamBuilder)
#define AAudioStreamBuilder_delete (aaudio_api_get()->AAudioStreamBuilder_delete)
#define AAudioStreamBuilder_openStream (aaudio_api_get()->AAudioStreamBuilder_openStream)
#define AAudioStreamBuilder_setBufferCapacityInFrames (aaudio_api_get()->AAudioStreamBuilder_setBufferCapacityInFrames)
#define AAudioStreamBuilder_setChannelCount (aaudio_api_get()->AAudioStreamBuilder_setChannelCount)
#define AAudioStreamBuilder_setContentType (aaudio_api_get()->AAudioStreamBuilder_setContentType)
#define AAudioStreamBuilder_setDataCallback (aaudio_api_get()->AAudioStreamBuilder_setDataCallback)
#define AAudioStreamBuilder_setDirection (aaudio_api_get()->AAudioStreamBuilder_setDirection)
#define AAudioStreamBuilder_setErrorCallback (aaudio_api_get()->AAudioStreamBuilder_setErrorCallback)
#define AAudioStreamBuilder_setFormat (aaudio_api_get()->AAudioStreamBuilder_setFormat)
#define AAudioStreamBuilder_setFramesPerDataCallback (aaudio_api_get()->AAudioStreamBuilder_setFramesPerDataCallback)
#define AAudioStreamBuilder_setPerformanceMode (aaudio_api_get()->AAudioStreamBuilder_setPerformanceMode)
#define AAudioStreamBuilder_setSampleRate (aaudio_api_get()->AAudioStreamBuilder_setSampleRate)
#define AAudioStreamBuilder_setSessionId (aaudio_api_get()->AAudioStreamBuilder_setSessionId)
#define AAudioStreamBuilder_setSharingMode (aaudio_api_get()->AAudioStreamBuilder_setSharingMode)
#define AAudioStreamBuilder_setUsage (aaudio_api_get()->AAudioStreamBuilder_setUsage)
#define AAudioStream_close (aaudio_api_get()->AAudioStream_close)
#define AAudioStream_getBufferCapacityInFrames (aaudio_api_get()->AAudioStream_getBufferCapacityInFrames)
#define AAudioStream_getBufferSizeInFrames (aaudio_api_get()->AAudioStream_getBufferSizeInFrames)
#define AAudioStream_getChannelCount (aaudio_api_get()->AAudioStream_getChannelCount)
#define AAudioStream_getDeviceId (aaudio_api_get()->AAudioStream_getDeviceId)
#define AAudioStream_getFormat (aaudio_api_get()->AAudioStream_getFormat)
#define AAudioStream_getFramesPerBurst (aaudio_api_get()->AAudioStream_getFramesPerBurst)
#define AAudioStream_getFramesPerDataCallback (aaudio_api_get()->AAudioStream_getFramesPerDataCallback)
#define AAudioStream_getPerformanceMode (aaudio_api_get()->AAudioStream_getPerformanceMode)
#define AAudioStream_getSampleRate (aaudio_api_get()->AAudioStream_getSampleRate)
#define AAudioStream_getSessionId (aaudio_api_get()->AAudioStream_getSessionId)
#define AAudioStream_getSharingMode (aaudio_api_get()->AAudioStream_getSharingMode)
#define AAudioStream_getState (aaudio_api_get()->AAudioStream_getState)
#define AAudioStream_getXRunCount (aaudio_api_get()->AAudioStream_getXRunCount)
#define AAudioStream_requestStart (aaudio_api_get()->AAudioStream_requestStart)
#define AAudioStream_requestStop (aaudio_api_get()->AAudioStream_requestStop)
#define AAudioStream_waitForStateChange (aaudio_api_get()->AAudioStream_waitForStateChange)
#endif

#endif

#endif
