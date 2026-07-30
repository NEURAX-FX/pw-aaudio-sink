/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef AAUDIO_BUFFER_IO_H
#define AAUDIO_BUFFER_IO_H

#include <spa/node/io.h>

static inline int aaudio_buffer_io_consumed(struct spa_io_buffers *io)
{
	io->status = SPA_STATUS_OK;
	return SPA_STATUS_HAVE_DATA;
}

#endif
