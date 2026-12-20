// gles_shared.h — ★★★ 12-18 the ONE EGL context the Android GPU views share (gles_renderer.cpp owns it): the waterfall and
// trace (gles_renderer.cpp) and the meters / readouts (gles_meters.cpp) all draw on the vibe-gpu render thread with it.
#pragma once
#include <EGL/egl.h>
namespace vgl {
/** Create the context once (render thread). False = no OpenGL ES 3.0 here. */
bool ensure();
EGLDisplay display();
EGLConfig config();
/** A window surface current (true), or the context with no window (uploads, deletes). */
bool makeCurrent(EGLSurface s);
void makeAny();
}
