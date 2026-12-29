android_abi = 'armeabi-v7a'
if host_machine.cpu_family() == 'aarch64'
  android_abi = 'arm64-v8a'
elif host_machine.cpu_family() == 'x86_64'
  android_abi = 'x86_64'
elif host_machine.cpu_family() == 'x86'
  android_abi = 'x86'
endif
android_native_dir = meson.current_source_dir() / android_abi

fmod = compiler.find_library('fmod', dirs: android_native_dir)
deps += [fmod]
