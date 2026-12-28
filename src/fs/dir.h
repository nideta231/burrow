// Reading one folder for the file view (the index is for search; browsing always reads the disk).
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace burrow::fs {

struct FileEntry {
    std::string name;
    uint64_t size = 0;
    int64_t mtime = 0;
    uint32_t mode = 0;
    uint32_t uid = 0, gid = 0;
    int64_t atime = 0, btime = 0;  // last read; created (0 = the drive does not record it)
    bool dir = false;      // a folder, or a link to one
    bool link = false;     // symbolic link
    bool broken = false;   // link to nothing
    bool hidden = false;   // starts with '.'
    int children = -1;     // folders: number of items (filled lazily), -1 = unknown
};

enum class SortField { Name, Size, Modified, Kind };

struct Listing {
    std::string path;
    std::vector<FileEntry> entries;
    int error = 0;           // errno when the folder could not be read
    std::string errorText;
};

bool listDir(const std::string& path, Listing& out);
// Natural order ("file2" before "file10"), folders first unless foldersFirst is false.
void sortEntries(std::vector<FileEntry>& v, SortField field, bool descending, bool foldersFirst);
int naturalCompare(const std::string& a, const std::string& b);
int countChildren(const std::string& dir, bool includeHidden);

struct DiskSpace {
    uint64_t total = 0, free = 0;
};
DiskSpace diskSpace(const std::string& path);

// Total size and file count of a folder tree (Properties). Stops early when cancel is set.
struct TreeSize {
    uint64_t bytes = 0, files = 0, folders = 0;
};
TreeSize treeSize(const std::string& path, const std::atomic<bool>& cancel);

bool statEntry(const std::string& path, FileEntry& out);

}  // namespace burrow::fs
