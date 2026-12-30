// Single translation unit that compiles the vendored miniaudio implementation.
// stb_vorbis's declarations are included first (header-only) so miniaudio enables its Vorbis
// decoder (MA_HAS_VORBIS); the stb_vorbis implementation itself lives in stb_vorbis_impl.cpp.

// The project defines NONLS to strip the Windows National Language Support declarations.
// miniaudio's Windows backends need CP_UTF8/WideCharToMultiByte from winnls.h, so restore NLS
// for this standalone translation unit (its PCH/forced includes are disabled in RTEA.vcxproj).
#if defined(_WIN32) && defined(NONLS)
#undef NONLS
#endif

#define STB_VORBIS_HEADER_ONLY
#include "../../../external/sources/stb_vorbis/stb_vorbis.c"

#define MINIAUDIO_IMPLEMENTATION
#include "../../../external/sources/miniaudio-0.11.26/miniaudio.h"
