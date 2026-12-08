project('spa-aaudio', 'c',
	version: '0.1.0',
	default_options: ['c_std=gnu11', 'warning_level=3', 'werror=true'])

cc = meson.get_compiler('c')
add_project_arguments(cc.get_supported_arguments(
	['-Wno-pedantic', '-Wno-unused-parameter', '-Wno-sign-compare']),
	language: 'c')
spa_dep = dependency('libspa-0.2', required: true)
if not cc.has_header_symbol('spa/support/loop.h', 'spa_loop_locked',
		dependencies: spa_dep)
	error('The libspa-0.2 headers do not provide spa_loop_locked(). ' +
		'Use compatible PipeWire/SPA development headers (e.g. PipeWire 1.6.8).')
endif
dl_dep = cc.find_library('dl', required: true)
threads_dep = dependency('threads')

backend_option = get_option('aaudio_backend')
native_aaudio_dep = cc.find_library('aaudio', required: false)
native_aaudio_header = cc.has_header('aaudio/AAudio.h')
hybris_dep = cc.find_library('hybris-common', required: false)
hybris_header = cc.has_header('hybris/common/dlfcn.h')

if backend_option == 'native'
	if not native_aaudio_dep.found() or not native_aaudio_header
		error('native backend requires the AAudio library and header')
	endif
	aaudio_backend = 'native'
elif backend_option == 'hybris'
	if not hybris_dep.found() or not hybris_header
		error('hybris backend requires libhybris-common and its headers')
	endif
	aaudio_backend = 'hybris'
elif native_aaudio_dep.found() and native_aaudio_header
	aaudio_backend = 'native'
elif hybris_dep.found() and hybris_header
	aaudio_backend = 'hybris'
else
	error('no usable AAudio backend found')
endif

aaudio_includes = [include_directories('.')]
aaudio_c_args = []
if aaudio_backend == 'native'
	aaudio_api_source = 'aaudio-api-native.c'
	aaudio_backend_deps = [native_aaudio_dep]
else
	aaudio_api_source = 'aaudio-api-hybris.c'
	aaudio_backend_deps = [hybris_dep]
	aaudio_includes += [include_directories('compat')]
	aaudio_c_args += [
		'-DAAUDIO_BACKEND_HYBRIS=1',
		'-DAAUDIO_HYBRIS_ENABLE_CFI=1',
	]
endif

aaudio_deps = [spa_dep, threads_dep] + aaudio_backend_deps

spa_aaudio = shared_library('spa-aaudio',
	['aaudio-sink.c', 'aaudio-config.c', 'aaudio-ring.c', aaudio_api_source],
	include_directories: aaudio_includes,
	c_args: aaudio_c_args,
	dependencies: aaudio_deps,
	install: true,
	install_dir: join_paths(get_option('libdir'), 'spa-0.2', 'aaudio'))

if get_option('build_tests')
	config_test = executable('aaudio-config-test',
		['aaudio-config-test.c', 'aaudio-config.c'],
		include_directories: aaudio_includes,
		c_args: aaudio_c_args,
		dependencies: [spa_dep] + aaudio_backend_deps)

	test('aaudio-config', config_test)

	ring_test = executable('aaudio-ring-test',
		['aaudio-ring-test.c', 'aaudio-ring.c'],
		dependencies: [spa_dep, threads_dep])

	test('aaudio-ring', ring_test)

	schedule_test = executable('aaudio-schedule-test',
		'aaudio-schedule-test.c')

	test('aaudio-schedule', schedule_test)

	buffer_io_test = executable('aaudio-buffer-io-test',
		'aaudio-buffer-io-test.c',
		dependencies: [spa_dep])

	test('aaudio-buffer-io', buffer_io_test)

	factory_test = executable('aaudio-factory-test',
		'aaudio-factory-test.c',
		dependencies: [spa_dep, dl_dep])

	test('aaudio-factory', factory_test,
		args: [spa_aaudio.full_path()])

	if aaudio_backend == 'hybris'
		api_test = executable('aaudio-api-hybris-test',
			['aaudio-api-hybris-test.c', 'aaudio-api-hybris.c'],
			include_directories: aaudio_includes,
			c_args: aaudio_c_args + ['-DAAUDIO_API_TESTING=1'],
			dependencies: [hybris_dep, threads_dep])

		test('aaudio-api-hybris', api_test)

		executable('aaudio-hybris-probe',
			['aaudio-hybris-probe.c', 'aaudio-api-hybris.c'],
			include_directories: aaudio_includes,
			c_args: aaudio_c_args,
			dependencies: [hybris_dep, threads_dep])
	endif

	install_data('aaudio-smoke-test.sh',
		install_dir: join_paths(get_option('datadir'), 'spa-aaudio'),
		install_mode: 'rwxr-xr-x')
endif

summary('AAudio backend', aaudio_backend)
