// Single translation unit that compiles the vendored Monocypher 4.0.2 implementation.
// Compiled without the project PCH (see RTEA.vcxproj) and without any platform crypto dependency.
// The vendored header wraps declarations in extern "C" for C++ (see monocypher.h).

#include "../../external/sources/monocypher/monocypher.c"
