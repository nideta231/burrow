// Tiny PNG encoder used for self-test screenshots and generated icons.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace burrow {

// `rgba` is width*height*4 bytes, top row first.
bool writePng(const std::string& path, int width, int height, const uint8_t* rgba,
              const std::vector<std::pair<std::string, std::string>>& text = {});

}  // namespace burrow
