#pragma once

// Platform OpenGL function loader: desktop OpenGL 3.3 core on Windows/Linux/macOS,
// OpenGL ES 3.2 on Android. Both expose the same function names via glad.
#ifdef __ANDROID__
#include "glad/gles2.h"
#define GLAD_LOAD_GL_FUNCTIONS gladLoadGLES2
#else
#include "GLHeader.h"
#define GLAD_LOAD_GL_FUNCTIONS gladLoadGL
#endif
