project('minizip', ['c', 'cpp'])

libname = 'minizip' #filename without extension and lib prefix
lib_include_dir = include_directories('include', 'src')

cc = meson.get_compiler('c')
cxx = meson.get_compiler('cpp')
if host_machine.system() == 'android'
	# Build from the bundled sources against the NDK's system zlib.
	zlib_dep = declare_dependency(dependencies: cc.find_library('z'))
	sources = files(
		'src/mz_crypt.c', 'src/mz_os.c', 'src/mz_os_posix.c',
		'src/mz_strm.c', 'src/mz_strm_buf.c', 'src/mz_strm_mem.c', 'src/mz_strm_os_posix.c',
		'src/mz_strm_pkcrypt.c', 'src/mz_strm_split.c', 'src/mz_strm_wzaes.c', 'src/mz_strm_zlib.c',
		'src/mz_zip.c', 'src/mz_zip_rw.c', 'src/mz_compat.c',
	)
	lib = static_library('minizip', sources, include_directories: lib_include_dir, dependencies: zlib_dep, c_args: ['-O2', '-DHAVE_ZLIB', '-DZLIB_COMPAT'])
	lib_dep = declare_dependency(link_with: lib, include_directories: lib_include_dir, dependencies: zlib_dep)
elif host_machine.cpu_family() == 'x86_64'
	lib = cc.find_library(libname, dirs:  meson.current_source_dir()/'_Bin', required: false)
	if not lib.found()
		lib = cxx.find_library(libname, dirs:  meson.current_source_dir()/'_Bin')
	endif
	lib_dep = declare_dependency(dependencies: lib, include_directories: lib_include_dir)
else
	lib = cc.find_library(libname+'-32', dirs:  meson.current_source_dir()/'_Bin', required: false)
	if not lib.found()
		lib = cxx.find_library(libname+'-32', dirs:  meson.current_source_dir()/'_Bin')
	endif
	lib_dep = declare_dependency(dependencies: lib, include_directories: lib_include_dir)
endif

meson.override_dependency(meson.project_name(), lib_dep)
