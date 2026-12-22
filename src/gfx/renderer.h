// Renderer fallback policy: opengles2 -> default -> software.
#pragma once

#include <string>
#include <vector>

namespace burrow {

enum class RendererKind { OpenGLES, OpenGL, Software };

struct RendererCandidate {
    const char* name;
    RendererKind kind;
};

// Env BURROW_FORCE_RENDERER can pin one of "opengles2", "default", "software".
std::vector<RendererCandidate> rendererCandidates(const char* forced);

// Encodes the renderer attempt chain for the boot log.
std::string rendererChainSummary(const std::vector<RendererCandidate>& candidates);

}  // namespace burrow
