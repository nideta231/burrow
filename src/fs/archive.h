// Archives through the tools every distro has (bsdtar from libarchive, tar, unzip, 7z, zip).
#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace burrow::fs {

bool isArchive(const std::string& name);
// Extracts into a new folder named after the archive inside destDir ("photos.zip" -> "photos/",
// or the single top folder when the archive has one). outPath = what was created.
bool extractArchive(const std::string& archive, const std::string& destDir, std::string& outPath,
                    const std::atomic<bool>* cancel, std::string& err);
// Format from the target name: .zip, .tar.gz, .tar.xz, .tar.zst, .7z
bool compressPaths(const std::vector<std::string>& sources, const std::string& target,
                   const std::atomic<bool>* cancel, std::string& err);
std::vector<std::string> archiveFormats();  // formats available on this system, e.g. {"zip", "tar.gz", ...}

}  // namespace burrow::fs
