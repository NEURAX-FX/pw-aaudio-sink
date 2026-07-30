/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include <spa/node/io.h>

#include "aaudio-buffer-io.h"

static void test_consumed_buffer_remains_recyclable(void)
{
	struct spa_io_buffers io = {
		.status = SPA_STATUS_HAVE_DATA,
		.buffer_id = 7,
	};

	assert(aaudio_buffer_io_consumed(&io) == SPA_STATUS_HAVE_DATA);
	assert(io.status == SPA_STATUS_OK);
	assert(io.buffer_id == 7);
}

int main(void)
{
	test_consumed_buffer_remains_recyclable();
	puts("aaudio-buffer-io-test: PASS");
	return 0;
}
