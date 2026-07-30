/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <assert.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <spa/node/node.h>
#include <spa/support/plugin.h>

typedef int (*factory_enum_func_t)(
		const struct spa_handle_factory **factory, uint32_t *index);

int main(int argc, char *argv[])
{
	const struct spa_handle_factory *factory = NULL;
	const struct spa_interface_info *interface_info = NULL;
	factory_enum_func_t enumerate;
	uint32_t index = 0;
	uint32_t interface_index = 0;
	void *handle;

	assert(argc == 2);
	handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
	if (handle == NULL) {
		fprintf(stderr, "dlopen failed: %s\n", dlerror());
		return 1;
	}
	enumerate = (factory_enum_func_t)dlsym(handle, "spa_handle_factory_enum");
	assert(enumerate != NULL);
	assert(enumerate(&factory, &index) == 1);
	assert(factory != NULL);
	assert(strcmp(factory->name, "api.aaudio.pcm.sink") == 0);
	assert(factory->get_size != NULL);
	assert(factory->init != NULL);
	assert(factory->enum_interface_info != NULL);
	assert(factory->enum_interface_info(factory, &interface_info,
			&interface_index) == 1);
	assert(interface_info != NULL);
	assert(strcmp(interface_info->type, SPA_TYPE_INTERFACE_Node) == 0);
	assert(factory->enum_interface_info(factory, &interface_info,
			&interface_index) == 0);
	assert(enumerate(&factory, &index) == 0);
	dlclose(handle);
	puts("aaudio-factory-test: PASS");
	return 0;
}
