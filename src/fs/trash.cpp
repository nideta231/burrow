#include "fs/trash.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>

#include "fs/dir.h"
#include "fs/fmt.h"

namespace burrow::fs {

namespace {

std::string dataHome() {
    const char* x = std::getenv("XDG_DATA_HOME");
    if (x && *x) return x;
    const char* h = std::getenv("HOME");
    return std::string(h ? h : "/") + "/.local/share";
}

void mkdirp(const std::string& p, mode_t mode) {
    std::string cur;
    for (size_t i = 0; i < p.size(); ++i) {
        cur.push_back(p[i]);
        if ((p[i] == '/' && i > 0) || i + 1 == p.size()) mkdir(cur.c_str(), mode);
    }
}

// Mount point of the filesystem holding `path` (walk up while st_dev stays the same).
std::string topDirOf(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return "/";
    dev_t dev = st.st_dev;
    std::string cur = parentPath(path);
    std::string last = path;
    while (true) {
        struct stat s;
        if (stat(cur.c_str(), &s) != 0 || s.st_dev != dev) return last == path ? parentPath(path) : last;
        if (cur == "/") return "/";
        last = cur;
        cur = parentPath(cur);
    }
}

// Picks the trash for `path` and whether info paths are relative to its top dir.
bool trashFor(const std::string& path, std::string& trash, std::string& top, std::string& err) {
    std::string home = homeTrashDir();
    struct stat ps, hs;
    if (lstat(path.c_str(), &ps) != 0) {
        err = std::strerror(errno);
        return false;
    }
    if (stat(dataHome().c_str(), &hs) == 0 && hs.st_dev == ps.st_dev) {
        trash = home;
        top.clear();
        return true;
    }
    top = topDirOf(path);
    std::string uid = std::to_string(getuid());
    // $top/.Trash/$uid when the admin made a shared sticky .Trash; else $top/.Trash-$uid.
    struct stat ts;
    std::string shared = joinPath(top, ".Trash");
    if (lstat(shared.c_str(), &ts) == 0 && S_ISDIR(ts.st_mode) && (ts.st_mode & S_ISVTX)) {
        trash = joinPath(shared, uid);
    } else {
        trash = joinPath(top, ".Trash-" + uid);
    }
    mkdirp(trash + "/files", 0700);
    mkdirp(trash + "/info", 0700);
    if (access((trash + "/files").c_str(), W_OK) != 0) {
        err = "This drive has no Trash you can write to";
        return false;
    }
    return true;
}

std::string isoNow() {
    time_t t = time(nullptr);
    struct tm lt;
    localtime_r(&t, &lt);
    char s[32];
    strftime(s, sizeof s, "%Y-%m-%dT%H:%M:%S", &lt);
    return s;
}

int64_t parseIso(const std::string& s) {
    struct tm t = {};
    if (sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) < 6) return 0;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    t.tm_isdst = -1;
    return int64_t(mktime(&t));
}

void readTrash(const std::string& trash, const std::string& top, std::vector<TrashItem>& out) {
    DIR* d = opendir((trash + "/info").c_str());
    if (!d) return;
    while (dirent* de = readdir(d)) {
        std::string n = de->d_name;
        if (n.size() <= 10 || n.compare(n.size() - 10, 10, ".trashinfo") != 0) continue;
        TrashItem it;
        it.infoPath = trash + "/info/" + n;
        it.trashedPath = trash + "/files/" + n.substr(0, n.size() - 10);
        std::ifstream in(it.infoPath);
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("Path=", 0) == 0) {
                std::string p = percentDecode(line.substr(5));
                it.originalPath = (!p.empty() && p[0] == '/') ? p : joinPath(top, p);
            } else if (line.rfind("DeletionDate=", 0) == 0) {
                it.deletedAt = parseIso(line.substr(13));
            }
        }
        FileEntry e;
        if (!statEntry(it.trashedPath, e)) continue;  // orphan info file
        it.dir = e.dir;
        it.size = e.size;
        out.push_back(std::move(it));
    }
    closedir(d);
}

}  // namespace

std::string homeTrashDir() {
    std::string t = dataHome() + "/Trash";
    mkdirp(t + "/files", 0700);
    mkdirp(t + "/info", 0700);
    return t;
}

bool removeTree(const std::string& path, std::string& err) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) {
        if (unlink(path.c_str()) != 0) {
            err = path + ": " + std::strerror(errno);
            return false;
        }
        return true;
    }
    DIR* d = opendir(path.c_str());
    if (!d) {
        err = path + ": " + std::strerror(errno);
        return false;
    }
    std::vector<std::string> names;
    while (dirent* de = readdir(d)) {
        std::string n = de->d_name;
        if (n != "." && n != "..") names.push_back(n);
    }
    closedir(d);
    for (auto& n : names)
        if (!removeTree(joinPath(path, n), err)) return false;
    if (rmdir(path.c_str()) != 0) {
        err = path + ": " + std::strerror(errno);
        return false;
    }
    return true;
}

bool trashPath(const std::string& path, TrashItem& out, std::string& err) {
    std::string trash, top;
    if (!trashFor(path, trash, top, err)) return false;
    std::string base = baseName(path);
    // Reserve a unique info file first (O_EXCL), as the spec requires, then move the file.
    std::string name = base;
    int fd = -1;
    for (int i = 1; i < 100000; ++i) {
        if (i > 1) {
            std::string stem = base, ext;
            size_t d = base.rfind('.');
            if (d != std::string::npos && d > 0) {
                stem = base.substr(0, d);
                ext = base.substr(d);
            }
            name = stem + "." + std::to_string(i) + ext;
        }
        std::string info = trash + "/info/" + name + ".trashinfo";
        fd = open(info.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0 && !exists(trash + "/files/" + name)) break;
        if (fd >= 0) {
            close(fd);
            unlink(info.c_str());
            fd = -1;
        }
    }
    if (fd < 0) {
        err = "Could not reserve a name in the Trash";
        return false;
    }
    std::string rel = top.empty() ? path : path.substr(top == "/" ? 1 : top.size() + 1);
    std::string body = "[Trash Info]\nPath=" + percentEncodePath(rel) + "\nDeletionDate=" + isoNow() + "\n";
    bool ok = write(fd, body.data(), body.size()) == ssize_t(body.size());
    close(fd);
    out.infoPath = trash + "/info/" + name + ".trashinfo";
    out.trashedPath = trash + "/files/" + name;
    out.originalPath = path;
    out.deletedAt = time(nullptr);
    if (!ok || rename(path.c_str(), out.trashedPath.c_str()) != 0) {
        err = baseName(path) + ": " + std::strerror(errno ? errno : EIO);
        unlink(out.infoPath.c_str());
        return false;
    }
    FileEntry e;
    if (statEntry(out.trashedPath, e)) {
        out.dir = e.dir;
        out.size = e.size;
    }
    return true;
}

bool restoreItem(const TrashItem& item, std::string& restoredTo, std::string& err) {
    std::string dir = parentPath(item.originalPath);
    mkdirp(dir, 0755);
    std::string name = uniqueName(dir, baseName(item.originalPath));
    restoredTo = joinPath(dir, name);
    if (rename(item.trashedPath.c_str(), restoredTo.c_str()) != 0) {
        err = baseName(item.originalPath) + ": " + std::strerror(errno);
        return false;
    }
    unlink(item.infoPath.c_str());
    return true;
}

bool deleteItem(const TrashItem& item, std::string& err) {
    if (!removeTree(item.trashedPath, err)) return false;
    unlink(item.infoPath.c_str());
    return true;
}

std::vector<TrashItem> listTrash() {
    std::vector<TrashItem> out;
    readTrash(homeTrashDir(), "", out);
    // Trash folders on other mounted drives.
    FILE* f = fopen("/proc/self/mounts", "r");
    if (f) {
        char dev[512], dir[4096], type[128];
        std::string uid = std::to_string(getuid());
        while (fscanf(f, "%511s %4095s %127s %*[^\n]", dev, dir, type) == 3) {
            std::string top = dir;
            for (std::string t : {joinPath(top, ".Trash-" + uid), joinPath(joinPath(top, ".Trash"), uid)})
                if (isDirectory(t + "/info")) readTrash(t, top, out);
        }
        fclose(f);
    }
    return out;
}

bool emptyTrash(std::string& err) {
    for (auto& it : listTrash())
        if (!deleteItem(it, err)) return false;
    return true;
}

uint64_t trashCount() {
    uint64_t n = 0;
    DIR* d = opendir((homeTrashDir() + "/files").c_str());
    if (!d) return 0;
    while (dirent* de = readdir(d))
        if (std::strcmp(de->d_name, ".") && std::strcmp(de->d_name, "..")) ++n;
    closedir(d);
    return n;
}

}  // namespace burrow::fs
