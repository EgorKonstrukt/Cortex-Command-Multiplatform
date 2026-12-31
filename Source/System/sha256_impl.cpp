// Single translation unit that compiles the vendored sha-2 (SHA-256) implementation.
// The vendored file is C99 and explicitly C++-compatible (see external/sources/sha256/README.md).
// Compiled without the project PCH (see RTEA.vcxproj) and without any platform crypto dependency.

#include "../../external/sources/sha256/sha-256.c"
