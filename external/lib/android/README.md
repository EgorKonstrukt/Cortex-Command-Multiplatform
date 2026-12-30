# Android bundled native libraries (removed)

The proprietary FMOD Android libraries (`libfmod.so`, `libfmodL.so`, `fmod.jar`) that were
previously documented here were replaced by the vendored open-source miniaudio + stb_vorbis
backend in plan card 12. No proprietary audio libraries or Java bindings are shipped anymore.

The stale FMOD binary files from the previous tree state were deleted in plan card 12.
