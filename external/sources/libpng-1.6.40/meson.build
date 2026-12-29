project('libpng', ['c', 'cpp'])

libname = 'png16-static' #filename without extension and lib prefix
lib_include_dir = include_directories('include')

cc = meson.get_compiler('c')
cxx = meson.get_compiler('cpp')
if host_machine.system() == 'android'
	# Build from the bundled sources against the NDK's system zlib.
	zlib_dep = declare_dependency(dependencies: cc.find_library('z'))
	sources = files(
		'src/png.c', 'src/pngerror.c', 'src/pngget.c', 'src/pngmem.c', 'src/pngpread.c',
		'src/pngread.c', 'src/pngrio.c', 'src/pngrtran.c', 'src/pngrutil.c', 'src/pngset.c',
		'src/pngtrans.c', 'src/pngwio.c', 'src/pngwrite.c', 'src/pngwtran.c', 'src/pngwutil.c',
		'src/arm/arm_init.c', 'src/arm/filter_neon_intrinsics.c', 'src/arm/palette_neon_intrinsics.c',
	)
	lib = static_library('png16', sources, include_directories: [lib_include_dir, include_directories('src')], dependencies: zlib_dep, c_args: ['-O2'])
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
