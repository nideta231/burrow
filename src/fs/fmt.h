// Path and display helpers shared by the file system layer and the UI (no UI dependencies).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace burrow::fs {

std::string joinPath(const std::string& dir, const std::string& name);
std::string parentPath(const std::string& path);  // "/a/b" -> "/a", "/" -> "/"
std::string baseName(const std::string& path);    // "/a/b.txt" -> "b.txt"
std::string extensionOf(const std::string& name); // "b.tar.gz" -> "gz" (lower case, no dot)
std::string stemOf(const std::string& name);      // "b.txt" -> "b"
std::string normalizePath(const std::string& path, const std::string& home);  // ~, //, /./, /../, trailing /
std::string tildePath(const std::string& path, const std::string& home);      // /home/me/x -> ~/x
std::vector<std::string> pathParts(const std::string& path);                  // "/a/b" -> {"/", "a", "b"}
bool isUnderPath(const std::string& path, const std::string& dir);

// "1.4 MB", "980 B" (1024-based, like Dolphin's default).
std::string formatBytes(uint64_t bytes);
// "Today 14:03", "Yesterday 09:12", "Mon 18:40", "12 Dec", "12 Dec 2024".
std::string formatDate(int64_t seconds, int64_t now);
std::string formatDateLong(int64_t seconds);  // "2026-12-22 14:03:11"
std::string formatCount(uint64_t n);          // "1,234,567"
std::string permissionString(uint32_t mode);  // "rwxr-xr-x"
std::string plural(uint64_t n, const char* one, const char* many);

// file:// URIs for the clipboard and the trash spec (percent-encoding of unsafe bytes).
std::string toFileUri(const std::string& path);
std::string fromFileUri(const std::string& uri);  // empty when it is not a local file URI
std::string percentEncodePath(const std::string& path);
std::string percentDecode(const std::string& s);

// "report.pdf" taken -> "report (2).pdf", then "(3)"...
std::string uniqueName(const std::string& dir, const std::string& name);
bool exists(const std::string& path);
bool isDirectory(const std::string& path);

}  // namespace burrow::fs
