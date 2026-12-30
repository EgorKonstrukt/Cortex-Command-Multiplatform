// Single translation unit that compiles the vendored stb_vorbis implementation.
// Compiled as C++ via #include so the MSVC project's PCH/forced-include settings remain uniform;
// stb_vorbis is C++-compatible and wraps its declarations in extern "C" when compiled as C++.

#include "../../../external/sources/stb_vorbis/stb_vorbis.c"
