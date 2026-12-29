# Android native libraries (for the Cortex Command Android port)

Installed 2026-12-29 for the Android port. Nothing here is wired into `meson.build` yet.

## FMOD Engine Core API 2.02.25
| Path | ABI | Notes |
|---|---|---|
| `arm64-v8a/libfmod.so`, `libfmodL.so` | AArch64 | release / logging builds |
| `armeabi-v7a/libfmod.so`, `libfmodL.so` | ARM | release / logging builds |
| `x86_64/libfmod.so`, `libfmodL.so` | x86-64 | release / logging builds (emulator) |
| `fmod.jar` | Java | `org.fmod.FMOD` glue class |

- Project headers are `external/include/fmod-2.2.13` (`FMOD_VERSION 0x00020220` = 2.02.20).
  FMOD only checks major.minor (`(header & 0xffffff00) == 0x20200`), so the 2.02.25
  libraries are compatible; verified on `cc_android`: `System_Create=0`, `getVersion lib=0x20225`, `init=0`.
- **`fmod.jar` is required in the APK** (e.g. `implementation(files(".../fmod.jar"))`): `libfmod.so`
  looks up `org.fmod.FMOD` from `JNI_OnLoad`; without it the app dies in `System.loadLibrary`
  with `ClassNotFoundException: Didn't find class "org.fmod.FMOD"`. A plain shell executable
  without an ART JavaVM also fails `System_Create` with `FMOD_ERR_INTERNAL (28)`.
- **Provenance:** these 2.02.25 binaries come from the public
  `Martenfur/FmodForFoxes` sample repo (`Samples/FmodForFoxes.Samples.Android/libs/...`,
  commit "Updated Android FMOD to 2.02.25", 2024-11-21). The official FMOD Engine download
  requires a free account on https://www.fmod.com/download; if available, prefer replacing
  these with the official SDK.
- **16 KB pages caveat:** these 2.02.25 libraries are 4 KB aligned (ELF LOAD align `0x1000`),
  so they load on 4 KB page devices and `cc_android`, but NOT on 16 KB page-size devices
  (e.g. `cc_android_16k`). Official FMOD 2.02.27+ / 2.03.05+ adds 16 KB alignment; download that
  from fmod.com and replace these files for 16 KB testing. (2.03 libs require matching 2.03 headers.)

## LZ4 1.9.3
| Path | Notes |
|---|---|
| `arm64-v8a/liblz4.a` | static, NDK r30 clang, API 24, `-O3 -fPIC` (lz4.c + lz4hc.c) |
| `x86_64/liblz4.a` | static, NDK r30 clang, API 24, `-O3 -fPIC` (lz4.c + lz4hc.c) |
| `../../sources/lz4-1.9.3/` | full v1.9.3 `lib/` source (lz4.h/lz4hc.h match `external/include/LZ4-1.9.3/LZ4`) |

Sources downloaded from https://github.com/lz4/lz4/archive/refs/tags/v1.9.3.tar.gz.
Exported symbols include `LZ4_compress_default`, `LZ4_compress_HC`, `LZ4_decompress_safe`.

## Verified porting toolchain notes
Tested on 2026-12-29 with a minimal JNI app built by Gradle and run on `cc_android`:
`Native C++20 OK / PSTL par_unseq sum=3000 / libGLESv3 link OK / libEGL link OK / FMOD header=0x20220 System_Create=0 getVersion=0 lib=0x20225 setOutput=0 init=0`.

- Gradle wrapper 9.1.0 + AGP 9.0.1 (CLI template versions) works; latest AGP 9.5.3 and standalone Gradle 9.9.4 are installed too.
  Run with Android Studio JBR 25 (`C:\Program Files\Android\Android Studio\jbr`) or JDK 21 (`C:\Program Files\Eclipse Adoptium\jdk-21.0.12.8-hotspot`).
- `compileSdk = 37` alone fails: AGP looks for `platforms/android-37`, but Google publishes `platforms/android-37.0`.
  Use `compileSdk = 37` **and** `compileSdkMinor = 0` in `build.gradle.kts` (AGP 9.0.1 + SDK 37.0 verified).
- SDK has NDK `30.0.16248370` and `28.2.13676358` (AGP 9.0.1 auto-installs 28.2 by default);
  pin `ndkVersion = "30.0.16248370"` to use r30. SDK CMake: `3.31.6` (`version = "3.31.6"`).
- NDK libc++ does not expose `std::execution::par_unseq` by default (`<execution>` empty policies -> compile error).
  Adding `-D_LIBCPP_ENABLE_EXPERIMENTAL` enables the std::thread PSTL backend; no TBB needed. Verified running on device.
- OpenGL ES/EGL: link `GLESv3` and `EGL` from the NDK sysroot (or generate a GLES loader with `glad2`, installed via pip).
- Pack `libfmod.so` in `src/main/jniLibs/<abi>/` (or a Gradle `jniLibs.srcDir`) and add `fmod.jar` as a Java dependency.
- SDL3 3.2.10 + SDL3_image bundled sources include `SDL3-3.2.10/android-project` (Gradle 8.12 / AGP 8.7.3 / compileSdk 35 template; platform 35 + build-tools 35.0.1 are installed and Gradle 8.12 is cached).
