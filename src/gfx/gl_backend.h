// Small wrapper so main can pick the desktop GL or GLES 3 ImGui backend at runtime.
#pragma once

struct ImDrawData;

namespace burrow {

enum class GlBackendKind { OpenGLES, OpenGL };

bool glBackendInit(GlBackendKind kind, const char* glslVersion);
void glBackendShutdown();
void glBackendNewFrame();
void glBackendRender(ImDrawData* drawData);

}  // namespace burrow
