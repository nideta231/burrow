#include "fs/fmt.h"

#include <sys/stat.h>

#include <cstdio>
#include <ctime>

namespace burrow::fs {

std::string joinPath(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    if (dir.back() == '/') return dir + name;
    return dir + "/" + name;
}

std::string parentPath(const std::string& p) {
    if (p.empty() || p == "/") return "/";
    size_t end = p.size();
    while (end > 1 && p[end - 1] == '/') --end;
    size_t s = p.rfind('/', end - 1);
    if (s == std::string::npos) return ".";
    if (s == 0) return "/";
    return p.substr(0, s);
}

std::string baseName(const std::string& p) {
    if (p == "/") return "/";
    size_t end = p.size();
    while (end > 1 && p[end - 1] == '/') --end;
    size_t s = p.rfind('/', end - 1);
    return p.substr(s == std::string::npos ? 0 : s + 1, end - (s == std::string::npos ? 0 : s + 1));
}

std::string extensionOf(const std::string& name) {
    size_t d = name.rfind('.');
    if (d == std::string::npos || d == 0 || d + 1 >= name.size()) return "";
    std::string e = name.substr(d + 1);
    for (char& c : e)
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return e;
}

std::string stemOf(const std::string& name) {
    size_t d = name.rfind('.');
    if (d == std::string::npos || d == 0) return name;
    // Keep double extensions together: "x.tar.gz" -> "x"
    if (d > 4 && name.compare(d - 4, 4, ".tar") == 0) return name.substr(0, d - 4);
    return name.substr(0, d);
}

std::string normalizePath(const std::string& in, const std::string& home) {
    std::string p = in;
    if (p == "~") p = home;
    else if (p.rfind("~/", 0) == 0) p = home + p.substr(1);
    if (p.empty() || p[0] != '/') p = home + "/" + p;
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < p.size()) {
        while (i < p.size() && p[i] == '/') ++i;
        size_t j = p.find('/', i);
        if (j == std::string::npos) j = p.size();
        std::string part = p.substr(i, j - i);
        i = j;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (!parts.empty()) parts.pop_back();
            continue;
        }
        parts.push_back(part);
    }
    std::string out;
    for (auto& s : parts) out += "/" + s;
    return out.empty() ? "/" : out;
}

std::string tildePath(const std::string& p, const std::string& home) {
    if (!home.empty() && home != "/" && (p == home || p.rfind(home + "/", 0) == 0)) return "~" + p.substr(home.size());
    return p;
}

std::vector<std::string> pathParts(const std::string& p) {
    std::vector<std::string> out{"/"};
    size_t i = 0;
    while (i < p.size()) {
        while (i < p.size() && p[i] == '/') ++i;
        size_t j = p.find('/', i);
        if (j == std::string::npos) j = p.size();
        if (j > i) out.push_back(p.substr(i, j - i));
        i = j;
    }
    return out;
}

bool isUnderPath(const std::string& path, const std::string& dir) {
    if (dir == "/") return !path.empty() && path[0] == '/';
    return path == dir || (path.size() > dir.size() && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == '/');
}

std::string formatBytes(uint64_t b) {
    const char* u[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    double v = double(b);
    int i = 0;
    while (v >= 1024.0 && i < 5) {
        v /= 1024.0;
        ++i;
    }
    char s[32];
    if (i == 0) std::snprintf(s, sizeof s, "%llu B", (unsigned long long)b);
    else std::snprintf(s, sizeof s, v < 10 ? "%.1f %s" : "%.0f %s", v, u[i]);
    return s;
}

std::string formatDate(int64_t t, int64_t now) {
    if (t <= 0) return "";
    time_t tt = time_t(t), tn = time_t(now);
    struct tm a, n;
    localtime_r(&tt, &a);
    localtime_r(&tn, &n);
    char s[48];
    struct tm startToday = n;
    startToday.tm_hour = startToday.tm_min = startToday.tm_sec = 0;
    int64_t today = int64_t(mktime(&startToday));
    if (t >= today && t < today + 86400) std::strftime(s, sizeof s, "Today %H:%M", &a);
    else if (t >= today - 86400 && t < today) std::strftime(s, sizeof s, "Yesterday %H:%M", &a);
    else if (t >= today - 6 * 86400 && t < today) std::strftime(s, sizeof s, "%a %H:%M", &a);
    else if (a.tm_year == n.tm_year) std::strftime(s, sizeof s, "%d %b", &a);
    else std::strftime(s, sizeof s, "%d %b %Y", &a);
    return s[0] == '0' ? std::string(s + 1) : std::string(s);
}

std::string formatDateLong(int64_t t) {
    time_t tt = time_t(t);
    struct tm a;
    localtime_r(&tt, &a);
    char s[48];
    std::strftime(s, sizeof s, "%Y-%m-%d %H:%M:%S", &a);
    return s;
}

std::string formatCount(uint64_t n) {
    std::string s = std::to_string(n), o;
    int c = 0;
    for (size_t i = s.size(); i-- > 0;) {
        o.insert(o.begin(), s[i]);
        if (++c % 3 == 0 && i > 0) o.insert(o.begin(), ',');
    }
    return o;
}

std::string permissionString(uint32_t m) {
    std::string s = "---------";
    const char* rwx = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i)
        if (m & (1u << (8 - i))) s[i] = rwx[i];
    if (m & S_ISUID) s[2] = (m & S_IXUSR) ? 's' : 'S';
    if (m & S_ISGID) s[5] = (m & S_IXGRP) ? 's' : 'S';
    if (m & S_ISVTX) s[8] = (m & S_IXOTH) ? 't' : 'T';
    return s;
}

std::string plural(uint64_t n, const char* one, const char* many) {
    return formatCount(n) + " " + (n == 1 ? one : many);
}

std::string percentEncodePath(const std::string& p) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : p) {
        bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
                    c == '-' || c == '_' || c == '.' || c == '~';
        if (safe) o.push_back(char(c));
        else {
            o.push_back('%');
            o.push_back(hex[c >> 4]);
            o.push_back(hex[c & 15]);
        }
    }
    return o;
}

std::string percentDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            auto hv = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
            o.push_back(char(hv(s[i + 1]) * 16 + hv(s[i + 2])));
            i += 2;
        } else {
            o.push_back(s[i]);
        }
    }
    return o;
}

std::string toFileUri(const std::string& path) { return "file://" + percentEncodePath(path); }

std::string fromFileUri(const std::string& uri) {
    std::string u = uri;
    while (!u.empty() && (u.back() == '\r' || u.back() == '\n')) u.pop_back();
    if (u.rfind("file://", 0) != 0) return u.size() && u[0] == '/' ? u : "";
    std::string rest = u.substr(7);
    if (rest.rfind("localhost/", 0) == 0) rest = rest.substr(9);
    if (rest.empty() || rest[0] != '/') return "";
    return percentDecode(rest);
}

bool exists(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

bool isDirectory(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string uniqueName(const std::string& dir, const std::string& name) {
    if (!exists(joinPath(dir, name))) return name;
    std::string stem = name, ext;
    size_t d = name.rfind('.');
    if (d != std::string::npos && d > 0) {
        stem = name.substr(0, d);
        ext = name.substr(d);
        if (stem.size() > 4 && stem.compare(stem.size() - 4, 4, ".tar") == 0) {
            ext = stem.substr(stem.size() - 4) + ext;
            stem.resize(stem.size() - 4);
        }
    }
    // "report (2)" -> continue counting from 2
    int start = 2;
    size_t open = stem.rfind(" (");
    if (open != std::string::npos && !stem.empty() && stem.back() == ')') {
        int n = std::atoi(stem.c_str() + open + 2);
        if (n >= 2) {
            start = n + 1;
            stem.resize(open);
        }
    }
    for (int i = start; i < 100000; ++i) {
        std::string cand = stem + " (" + std::to_string(i) + ")" + ext;
        if (!exists(joinPath(dir, cand))) return cand;
    }
    return name + ".copy";
}

}  // namespace burrow::fs
