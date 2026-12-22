// Runtime-selected ImGui OpenGL backend: GLES 3 on Android (and when available on desktop),
// desktop OpenGL as the default fallback on Linux.
#include "gfx/gl_backend.h"

#include "imgui.h"

extern bool ImGui_ImplOpenGL3ES_Init(const char* glsl_version);
extern void ImGui_ImplOpenGL3ES_Shutdown();
extern void ImGui_ImplOpenGL3ES_NewFrame();
extern void ImGui_ImplOpenGL3ES_RenderDrawData(ImDrawData* draw_data);

#if !defined(__ANDROID__)
#include "imgui_impl_opengl3.h"
#endif

namespace burrow {
namespace {
GlBackendKind gActive = GlBackendKind::OpenGLES;
bool gInitialized = false;
}  // namespace

bool glBackendInit(GlBackendKind kind, const char* glslVersion) {
    gActive = kind;
    if (kind == GlBackendKind::OpenGLES) {
        gInitialized = ImGui_ImplOpenGL3ES_Init(glslVersion);
        return gInitialized;
    }
#if !defined(__ANDROID__)
    gInitialized = ImGui_ImplOpenGL3_Init(glslVersion);
    return gInitialized;
#else
    return false;
#endif
}

void glBackendShutdown() {
    if (!gInitialized) return;
    gInitialized = false;
#if !defined(__ANDROID__)
    if (gActive == GlBackendKind::OpenGL) ImGui_ImplOpenGL3_Shutdown();
    else
#endif
        ImGui_ImplOpenGL3ES_Shutdown();
}

void glBackendNewFrame() {
    if (!gInitialized) return;
#if !defined(__ANDROID__)
    if (gActive == GlBackendKind::OpenGL) ImGui_ImplOpenGL3_NewFrame();
    else
#endif
        ImGui_ImplOpenGL3ES_NewFrame();
}

void glBackendRender(ImDrawData* drawData) {
    if (!gInitialized) return;
#if !defined(__ANDROID__)
    if (gActive == GlBackendKind::OpenGL) ImGui_ImplOpenGL3_RenderDrawData(drawData);
    else
#endif
        ImGui_ImplOpenGL3ES_RenderDrawData(drawData);
}

}  // namespace burrow
