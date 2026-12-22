#include "gfx/gl_api.h"

#include <SDL3/SDL.h>

namespace burrow {

GlApi gl{};

template <class T>
static bool loadOne(const char* name, T& fn) {
    fn = reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
    if (!fn) SDL_Log("GL missing function: %s", name);
    return fn != nullptr;
}

bool GlApi::load() {
    bool ok = true;
    ok &= loadOne("glGetString", GetString);
    ok &= loadOne("glViewport", Viewport);
    ok &= loadOne("glClearColor", ClearColor);
    ok &= loadOne("glClear", Clear);
    ok &= loadOne("glReadPixels", ReadPixels);
    ok &= loadOne("glGenTextures", GenTextures);
    ok &= loadOne("glBindTexture", BindTexture);
    ok &= loadOne("glTexImage2D", TexImage2D);
    ok &= loadOne("glTexParameteri", TexParameteri);
    ok &= loadOne("glDeleteTextures", DeleteTextures);
    ok &= loadOne("glGenFramebuffers", GenFramebuffers);
    ok &= loadOne("glBindFramebuffer", BindFramebuffer);
    ok &= loadOne("glFramebufferTexture2D", FramebufferTexture2D);
    ok &= loadOne("glCheckFramebufferStatus", CheckFramebufferStatus);
    ok &= loadOne("glDeleteFramebuffers", DeleteFramebuffers);
    ok &= loadOne("glPixelStorei", PixelStorei);
    ok &= loadOne("glDisable", Disable);
    ok &= loadOne("glEnable", Enable);
    ok &= loadOne("glBlendFunc", BlendFunc);
    return ok;
}

}  // namespace burrow
