// The sidebar's data: standard folders, bookmarks, drives (mounted or not) and their free space.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace burrow::fs {

enum class PlaceKind { Home, Desktop, Documents, Downloads, Music, Pictures, Videos, Projects, Trash, Root,
                       Bookmark, Drive, Removable, Phone };

struct Place {
    PlaceKind kind = PlaceKind::Bookmark;
    std::string label;
    std::string path;         // mount point / folder (empty for an unmounted drive)
    std::string device;       // /dev/sdb1 for drives
    std::string fsType;
    uint64_t total = 0, free = 0;
    bool mounted = true;
    bool removable = false;
    bool system = false;      // the drive that holds "/"
};

// Home, Desktop, Documents, Downloads, Music, Pictures, Videos (from user-dirs.dirs), Trash, "/".
std::vector<Place> standardPlaces();
// Partitions from lsblk (label, size, mount state); excludes swap, EFI and boot partitions.
std::vector<Place> drives();
bool mountDrive(const std::string& device, std::string& mountPoint, std::string& err);
bool unmountDrive(const std::string& device, std::string& err);
bool ejectDrive(const std::string& device, std::string& err);  // unmount + power off (USB)

// Bookmarks: ~/.config/burrow/bookmarks, one path per line (+ GTK bookmarks, read-only).
std::vector<Place> bookmarks();
bool addBookmark(const std::string& path, std::string& err);
bool removeBookmark(const std::string& path, std::string& err);
bool isBookmarked(const std::string& path);
std::string xdgUserDir(const char* key, const std::string& fallbackName);  // "DOWNLOAD" -> ~/Downloads

}  // namespace burrow::fs
