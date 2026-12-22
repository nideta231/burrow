#include "fs/places.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>

#include "fs/dir.h"
#include "fs/fmt.h"
#include "fs/launch.h"

namespace burrow::fs {

namespace {
std::string home() {
    const char* h = std::getenv("HOME");
    return h && *h ? h : "/";
}
std::string configHome() {
    const char* x = std::getenv("XDG_CONFIG_HOME");
    return x && *x ? x : home() + "/.config";
}
std::string bookmarksFile() {
    std::string d = configHome() + "/burrow";
    mkdir(d.c_str(), 0700);
    return d + "/bookmarks";
}
}  // namespace

std::string xdgUserDir(const char* key, const std::string& fallback) {
    std::ifstream in(configHome() + "/user-dirs.dirs");
    std::string line, want = std::string("XDG_") + key + "_DIR=";
    while (std::getline(in, line)) {
        if (line.rfind(want, 0) != 0) continue;
        std::string v = line.substr(want.size());
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
        if (v.rfind("$HOME", 0) == 0) v = home() + v.substr(5);
        if (v == home()) return "";  // disabled (points at home itself)
        return v;
    }
    std::string p = joinPath(home(), fallback);
    return isDirectory(p) ? p : "";
}

std::vector<Place> standardPlaces() {
    std::vector<Place> v;
    v.push_back({PlaceKind::Home, "Home", home()});
    struct D {
        PlaceKind k;
        const char* key;
        const char* label;
        const char* fallback;
    };
    const D dirs[] = {{PlaceKind::Desktop, "DESKTOP", "Desktop", "Desktop"},
                      {PlaceKind::Documents, "DOCUMENTS", "Documents", "Documents"},
                      {PlaceKind::Downloads, "DOWNLOAD", "Downloads", "Downloads"},
                      {PlaceKind::Pictures, "PICTURES", "Pictures", "Pictures"},
                      {PlaceKind::Music, "MUSIC", "Music", "Music"},
                      {PlaceKind::Videos, "VIDEOS", "Videos", "Videos"}};
    for (auto& d : dirs) {
        std::string p = xdgUserDir(d.key, d.fallback);
        if (!p.empty() && isDirectory(p)) v.push_back({d.k, d.label, p});
    }
    for (const char* proj : {"Workspace", "Projects", "Code", "src", "dev"}) {
        std::string p = joinPath(home(), proj);
        if (isDirectory(p)) {
            v.push_back({PlaceKind::Projects, proj, p});
            break;
        }
    }
    v.push_back({PlaceKind::Trash, "Trash", "trash:///"});
    v.push_back({PlaceKind::Root, "Computer", "/"});
    return v;
}

namespace {
// Parses lsblk -P lines: KEY="value" KEY="value" ...
std::map<std::string, std::string> parsePairs(const std::string& line) {
    std::map<std::string, std::string> m;
    size_t i = 0;
    while (i < line.size()) {
        size_t eq = line.find("=\"", i);
        if (eq == std::string::npos) break;
        std::string key = line.substr(i, eq - i);
        while (!key.empty() && key[0] == ' ') key.erase(0, 1);
        size_t end = eq + 2;
        std::string val;
        while (end < line.size() && line[end] != '"') {
            if (line[end] == '\\' && end + 3 < line.size() && line[end + 1] == 'x') {
                val.push_back(char(std::strtol(line.substr(end + 2, 2).c_str(), nullptr, 16)));
                end += 4;
            } else {
                val.push_back(line[end++]);
            }
        }
        m[key] = val;
        i = end + 1;
    }
    return m;
}
}  // namespace

std::vector<Place> drives() {
    std::vector<Place> out;
    std::string txt;
    if (runCapture({"lsblk", "-P", "-b", "-o", "PATH,LABEL,SIZE,FSTYPE,MOUNTPOINT,RM,HOTPLUG,TYPE,PARTLABEL,MODEL,TRAN"},
                   txt) != 0)
        return out;
    size_t a = 0;
    while (a < txt.size()) {
        size_t b = txt.find('\n', a);
        if (b == std::string::npos) b = txt.size();
        auto m = parsePairs(txt.substr(a, b - a));
        a = b + 1;
        std::string type = m["TYPE"], fs = m["FSTYPE"], mp = m["MOUNTPOINT"];
        if ((type != "part" && type != "disk" && type != "crypt" && type != "lvm") || fs.empty()) continue;
        if (fs == "swap" || fs == "crypto_LUKS" || fs == "LVM2_member" || fs == "linux_raid_member") continue;
        if (mp == "/boot" || mp == "/boot/efi" || mp == "/efi" || mp == "[SWAP]") continue;
        if (mp.empty() && fs == "vfat" && m["SIZE"].size() <= 10 && std::strtoull(m["SIZE"].c_str(), nullptr, 10) < (2ull << 30))
            continue;  // small unmounted FAT partition: almost always an EFI partition
        Place p;
        p.kind = (m["RM"] == "1" || m["HOTPLUG"] == "1" || m["TRAN"] == "usb") ? PlaceKind::Removable : PlaceKind::Drive;
        p.removable = p.kind == PlaceKind::Removable;
        p.device = m["PATH"];
        p.fsType = fs;
        p.path = mp;
        p.mounted = !mp.empty();
        p.system = mp == "/";
        p.total = std::strtoull(m["SIZE"].c_str(), nullptr, 10);
        std::string label = !m["LABEL"].empty() ? m["LABEL"] : !m["PARTLABEL"].empty() ? m["PARTLABEL"] : "";
        if (label.empty()) label = p.system ? "System" : formatBytes(p.total) + " drive";
        p.label = label;
        if (p.mounted) {
            DiskSpace s = diskSpace(mp);
            p.total = s.total;
            p.free = s.free;
        }
        // btrfs subvolumes of the same device show up once.
        bool dup = false;
        for (auto& o : out)
            if (o.device == p.device) dup = true;
        if (!dup) out.push_back(p);
    }
    std::stable_sort(out.begin(), out.end(), [](const Place& x, const Place& y) {
        if (x.system != y.system) return x.system;
        return x.removable < y.removable;
    });
    return out;
}

bool mountDrive(const std::string& device, std::string& mp, std::string& err) {
    std::string out;
    int rc = runCapture({"udisksctl", "mount", "--no-user-interaction", "-b", device}, out);
    if (rc != 0) {
        err = rc == -1 ? "udisksctl is not installed" : out;
        return false;
    }
    // "Mounted /dev/sdb1 at /run/media/me/USB"
    size_t at = out.find(" at ");
    if (at != std::string::npos) {
        mp = out.substr(at + 4);
        while (!mp.empty() && (mp.back() == '\n' || mp.back() == '.')) mp.pop_back();
    }
    return true;
}

bool unmountDrive(const std::string& device, std::string& err) {
    std::string out;
    if (runCapture({"udisksctl", "unmount", "--no-user-interaction", "-b", device}, out) != 0) {
        err = out.find("target is busy") != std::string::npos ? "The drive is still in use (an open file or terminal)" : out;
        return false;
    }
    return true;
}

bool ejectDrive(const std::string& device, std::string& err) {
    if (!unmountDrive(device, err)) return false;
    std::string out;
    runCapture({"udisksctl", "power-off", "--no-user-interaction", "-b", device}, out);
    return true;
}

std::vector<Place> bookmarks() {
    std::vector<Place> v;
    std::ifstream in(bookmarksFile());
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        Place p;
        p.kind = PlaceKind::Bookmark;
        size_t tab = line.find('\t');
        p.path = tab == std::string::npos ? line : line.substr(0, tab);
        p.label = tab == std::string::npos ? baseName(p.path) : line.substr(tab + 1);
        p.mounted = isDirectory(p.path);
        v.push_back(p);
    }
    // GTK (Nautilus/Thunar) bookmarks too, so a user switching over keeps them.
    std::ifstream gtk(configHome() + "/gtk-3.0/bookmarks");
    while (std::getline(gtk, line)) {
        size_t sp = line.find(' ');
        std::string uri = sp == std::string::npos ? line : line.substr(0, sp);
        std::string p = fromFileUri(uri);
        if (p.empty() || !isDirectory(p)) continue;
        bool dup = false;
        for (auto& b : v)
            if (b.path == p) dup = true;
        for (auto& s : standardPlaces())
            if (s.path == p) dup = true;
        if (dup) continue;
        v.push_back({PlaceKind::Bookmark, sp == std::string::npos ? baseName(p) : line.substr(sp + 1), p});
    }
    return v;
}

bool isBookmarked(const std::string& path) {
    for (auto& b : bookmarks())
        if (b.path == path) return true;
    return false;
}

bool addBookmark(const std::string& path, std::string& err) {
    if (isBookmarked(path)) return true;
    std::ofstream out(bookmarksFile(), std::ios::app);
    out << path << "\n";
    if (!out) {
        err = "Could not save the bookmark";
        return false;
    }
    return true;
}

bool removeBookmark(const std::string& path, std::string& err) {
    std::ifstream in(bookmarksFile());
    std::vector<std::string> keep;
    std::string line;
    bool found = false;
    while (std::getline(in, line)) {
        std::string p = line.substr(0, line.find('\t'));
        if (p == path) found = true;
        else if (!line.empty()) keep.push_back(line);
    }
    in.close();
    if (!found) {
        err = "That bookmark comes from GTK; remove it in ~/.config/gtk-3.0/bookmarks";
        return false;
    }
    std::ofstream out(bookmarksFile(), std::ios::trunc);
    for (auto& l : keep) out << l << "\n";
    return bool(out);
}

}  // namespace burrow::fs
