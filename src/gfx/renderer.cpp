#include "gfx/renderer.h"

#include <cstring>

namespace burrow {

std::vector<RendererCandidate> rendererCandidates(const char* forced) {
    if (forced && *forced) {
        if (!std::strcmp(forced, "opengles2")) return {{"opengles2", RendererKind::OpenGLES}};
        if (!std::strcmp(forced, "default")) return {{"default", RendererKind::OpenGL}};
        if (!std::strcmp(forced, "software")) return {{"software", RendererKind::Software}};
    }
    return {{"opengles2", RendererKind::OpenGLES},
            {"default", RendererKind::OpenGL},
            {"software", RendererKind::Software}};
}

std::string rendererChainSummary(const std::vector<RendererCandidate>& candidates) {
    std::string out;
    for (size_t i = 0; i < candidates.size(); ++i) {
        if (i) out += " -> ";
        out += candidates[i].name;
    }
    return out;
}

}  // namespace burrow
