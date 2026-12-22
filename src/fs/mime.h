// File types and the apps that open them, from the same freedesktop databases every Linux
// desktop uses (shared-mime-info globs, .desktop files, mimeapps.list).
#pragma once

#include <string>
#include <vector>

namespace burrow::fs {

// "application/pdf"; folders are "inode/directory". Falls back to a content sniff
// (text vs binary) when the name has no known pattern.
std::string mimeForName(const std::string& name);
std::string mimeForPath(const std::string& path, bool isDir);
// "PDF document" (from /usr/share/mime/<type>.xml), or a readable fallback.
std::string mimeDescription(const std::string& mime);
// Coarse kind used for icons and colours.
enum class FileKind { Folder, Text, Code, Image, Video, Audio, Archive, Pdf, Document, Spreadsheet, Presentation,
                      Executable, Font, DiskImage, Other };
FileKind kindFor(const std::string& name, bool isDir);
const char* kindLabel(FileKind k);

struct DesktopApp {
    std::string id;     // "org.kde.okular.desktop"
    std::string name;   // "Okular"
    std::string exec;   // Exec= line
    std::string icon;
    bool terminal = false;
    std::vector<std::string> mimes;
};

std::vector<DesktopApp> appsForMime(const std::string& mime);  // default first
bool defaultAppFor(const std::string& mime, DesktopApp& out);
bool setDefaultApp(const std::string& mime, const std::string& desktopId, std::string& err);
std::vector<DesktopApp> allApps();
void reloadApps();

// Expands %f %F %u %U %i %c %k; returns argv.
std::vector<std::string> buildExecArgs(const DesktopApp& app, const std::vector<std::string>& paths);

}  // namespace burrow::fs
