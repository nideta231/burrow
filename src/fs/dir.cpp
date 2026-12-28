#include "fs/dir.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "fs/fmt.h"

namespace burrow::fs {

namespace {
// statx instead of stat: same cost, and it also knows when a file was created.
bool look(int dirfd, const char* path, bool follow, struct statx& st) {
    return statx(dirfd, path, (follow ? 0 : AT_SYMLINK_NOFOLLOW) | AT_NO_AUTOMOUNT, STATX_BASIC_STATS | STATX_BTIME, &st) == 0;
}

bool describe(int dirfd, const char* path, FileEntry& e) {
    struct statx st;
    if (!look(dirfd, path, false, st)) return false;
    e.hidden = !e.name.empty() && e.name[0] == '.';
    e.link = S_ISLNK(st.stx_mode);
    e.dir = S_ISDIR(st.stx_mode);
    e.size = e.dir ? 0 : uint64_t(st.stx_size);
    e.mtime = int64_t(st.stx_mtime.tv_sec);
    e.atime = int64_t(st.stx_atime.tv_sec);
    e.btime = st.stx_mask & STATX_BTIME ? int64_t(st.stx_btime.tv_sec) : 0;
    e.mode = st.stx_mode;
    e.uid = st.stx_uid;
    e.gid = st.stx_gid;
    if (e.link) {
        if (look(dirfd, path, true, st)) {
            e.dir = S_ISDIR(st.stx_mode);
            e.size = e.dir ? 0 : uint64_t(st.stx_size);
        } else {
            e.broken = true;
        }
    }
    return true;
}
}  // namespace

bool statEntry(const std::string& path, FileEntry& e) {
    e.name = baseName(path);
    return describe(AT_FDCWD, path.c_str(), e);
}

bool listDir(const std::string& path, Listing& out) {
    out.path = path;
    out.entries.clear();
    out.error = 0;
    out.errorText.clear();
    int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        out.error = errno;
        out.errorText = errno == EACCES ? "You don't have permission to open this folder."
                        : errno == ENOENT ? "This folder no longer exists."
                                          : std::strerror(errno);
        return false;
    }
    DIR* d = fdopendir(fd);
    if (!d) {
        close(fd);
        out.error = errno;
        out.errorText = std::strerror(errno);
        return false;
    }
    while (dirent* de = readdir(d)) {
        const char* n = de->d_name;
        if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) continue;
        FileEntry e;
        e.name = n;
        if (!describe(fd, n, e)) continue;
        out.entries.push_back(std::move(e));
    }
    closedir(d);
    return true;
}

int naturalCompare(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        unsigned char ca = a[i], cb = b[j];
        if (std::isdigit(ca) && std::isdigit(cb)) {
            size_t i2 = i, j2 = j;
            while (i2 < a.size() && a[i2] == '0') ++i2;
            while (j2 < b.size() && b[j2] == '0') ++j2;
            size_t ie = i2, je = j2;
            while (ie < a.size() && std::isdigit((unsigned char)a[ie])) ++ie;
            while (je < b.size() && std::isdigit((unsigned char)b[je])) ++je;
            if (ie - i2 != je - j2) return ie - i2 < je - j2 ? -1 : 1;
            int c = a.compare(i2, ie - i2, b, j2, je - j2);
            if (c) return c < 0 ? -1 : 1;
            i = ie;
            j = je;
            continue;
        }
        int la = std::tolower(ca), lb = std::tolower(cb);
        if (la != lb) return la < lb ? -1 : 1;
        ++i;
        ++j;
    }
    if (i < a.size()) return 1;
    if (j < b.size()) return -1;
    return a.compare(b) < 0 ? -1 : a.compare(b) > 0 ? 1 : 0;
}

void sortEntries(std::vector<FileEntry>& v, SortField f, bool desc, bool foldersFirst) {
    std::stable_sort(v.begin(), v.end(), [&](const FileEntry& a, const FileEntry& b) {
        if (foldersFirst && a.dir != b.dir) return a.dir;
        int c = 0;
        switch (f) {
            case SortField::Name: c = naturalCompare(a.name, b.name); break;
            case SortField::Size:
                if (a.dir && b.dir) c = (a.children < b.children) ? -1 : (a.children > b.children ? 1 : 0);
                else c = a.size < b.size ? -1 : (a.size > b.size ? 1 : 0);
                break;
            case SortField::Modified: c = a.mtime < b.mtime ? -1 : (a.mtime > b.mtime ? 1 : 0); break;
            case SortField::Kind: {
                std::string ea = a.dir ? "" : extensionOf(a.name), eb = b.dir ? "" : extensionOf(b.name);
                c = ea.compare(eb);
                c = c < 0 ? -1 : c > 0 ? 1 : 0;
                break;
            }
        }
        if (c == 0) c = naturalCompare(a.name, b.name);
        return desc ? c > 0 : c < 0;
    });
}

int countChildren(const std::string& dir, bool includeHidden) {
    DIR* d = opendir(dir.c_str());
    if (!d) return -1;
    int n = 0;
    while (dirent* de = readdir(d)) {
        const char* s = de->d_name;
        if (s[0] == '.' && (s[1] == 0 || (s[1] == '.' && s[2] == 0))) continue;
        if (!includeHidden && s[0] == '.') continue;
        ++n;
    }
    closedir(d);
    return n;
}

DiskSpace diskSpace(const std::string& path) {
    DiskSpace s;
    struct statvfs v;
    if (statvfs(path.c_str(), &v) == 0) {
        s.total = uint64_t(v.f_blocks) * v.f_frsize;
        s.free = uint64_t(v.f_bavail) * v.f_frsize;
    }
    return s;
}

TreeSize treeSize(const std::string& root, const std::atomic<bool>& cancel) {
    TreeSize t;
    std::vector<std::string> stack{root};
    struct stat rs;
    if (lstat(root.c_str(), &rs) != 0) return t;
    if (!S_ISDIR(rs.st_mode)) {
        t.bytes = uint64_t(rs.st_size);
        t.files = 1;
        return t;
    }
    dev_t dev = rs.st_dev;
    while (!stack.empty() && !cancel) {
        std::string dir = std::move(stack.back());
        stack.pop_back();
        int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) continue;
        DIR* d = fdopendir(fd);
        if (!d) {
            close(fd);
            continue;
        }
        while (dirent* de = readdir(d)) {
            const char* n = de->d_name;
            if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) continue;
            struct stat st;
            if (fstatat(fd, n, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
            if (S_ISDIR(st.st_mode)) {
                ++t.folders;
                if (st.st_dev == dev) stack.push_back(joinPath(dir, n));
            } else {
                ++t.files;
                if (S_ISREG(st.st_mode)) t.bytes += uint64_t(st.st_size);  // links copy as links: 0 bytes
            }
        }
        closedir(d);
    }
    return t;
}

}  // namespace burrow::fs
