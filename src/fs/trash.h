// The freedesktop.org Trash (shared with Dolphin, Nautilus, Thunar...):
// ~/.local/share/Trash for the home drive, $drive/.Trash-$uid on other drives.
// https://specifications.freedesktop.org/trash-spec/latest/
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace burrow::fs {

struct TrashItem {
    std::string trashedPath;   // .../Trash/files/<name>
    std::string infoPath;      // .../Trash/info/<name>.trashinfo
    std::string originalPath;  // where it came from
    int64_t deletedAt = 0;
    uint64_t size = 0;
    bool dir = false;
};

std::string homeTrashDir();  // created on demand
bool trashPath(const std::string& path, TrashItem& out, std::string& err);
bool restoreItem(const TrashItem& item, std::string& restoredTo, std::string& err);  // renames on clash
bool deleteItem(const TrashItem& item, std::string& err);  // forever
std::vector<TrashItem> listTrash();
bool emptyTrash(std::string& err);
uint64_t trashCount();

// rm -rf without following links; returns false on the first failure (errno text in err).
bool removeTree(const std::string& path, std::string& err);

}  // namespace burrow::fs
