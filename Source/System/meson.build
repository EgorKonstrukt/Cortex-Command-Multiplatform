sources += files(
'Base64/base64.cpp',
'MicroPather/micropather.cpp',
'Semver200/Semver200_comparator.cpp',
'Semver200/Semver200_modifier.cpp',
'Semver200/Semver200_parser.cpp',
'StandardIncludes.cpp',
'AllegroTools.cpp',
'Atom.cpp',
'ContentFile.cpp',
'Controller.cpp',
'GenericSavedData.cpp',
'Writer.cpp',
'Box.cpp',
'Entity.cpp',
'Vector.cpp',
'Reader.cpp',
'Color.cpp',
'InputScheme.cpp',
'RTETools.cpp',
'System.cpp',
'DeterminismChecker.cpp',
'NetSocket.cpp',
'NetProtocol.cpp',
'NetConnection.cpp',
'NetCrypto.cpp',
'NetPortMapper.cpp',
'NetLog.cpp',
'NetSelfTest.cpp',
'Sha256.cpp',
'ModManifest.cpp',
'ModSync.cpp',
'PlayerInputFrame.cpp',
'PlayerColorTable.cpp',
'SelfTest.cpp',
'InputScript.cpp',
'SimConfig.cpp',
'InputMapping.cpp',
'PathFinder.cpp',
'DataModule.cpp',
'Timer.cpp',
'RTEError.cpp',
'Matrix.cpp',
'Serializable.cpp',
'PieQuadrant.cpp',
'Profiler.cpp',
'SpatialPartitionGrid.cpp',
)

if host_machine.system() == 'android'
sources += files('AndroidStorage.cpp', 'TouchControls.cpp')
endif

# Vendored SHA-256 implementation translation unit (isolated from the project PCH; no extra deps).
sha256_impl_lib = static_library(
  'Sha256Impl',
  files('sha256_impl.cpp'),
  include_directories: external_inc_dirs,
)
source_libs += sha256_impl_lib

# Vendored Monocypher 4.0.2 implementation translation unit (Phase 9; isolated from the project PCH).
monocypher_impl_lib = static_library(
  'MonocypherImpl',
  files('monocypher_impl.cpp'),
  include_directories: external_inc_dirs,
)
source_libs += monocypher_impl_lib

# Audio backend (vendored miniaudio + stb_vorbis) is built as a small static library without the
# project's precompiled header, since miniaudio's implementation TU must be compiled standalone.
audio_backend_lib = static_library(
  'AudioBackend',
  files(
    'Audio/AudioChannel.cpp',
    'Audio/AudioClip.cpp',
    'Audio/AudioDsp.cpp',
    'Audio/AudioEngine.cpp',
    'Audio/AudioVoiceManager.cpp',
    'Audio/miniaudio_impl.cpp',
    'Audio/stb_vorbis_impl.cpp',
  ),
  include_directories: external_inc_dirs,
)
source_libs += audio_backend_lib

# miniaudio runtime-loads ALSA/PulseAudio via dlopen; link libdl where it exists as a separate library.
dl_dep = compiler.find_library('dl', required: false)
if dl_dep.found()
  deps += dl_dep
endif