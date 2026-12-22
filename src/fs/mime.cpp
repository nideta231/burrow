#include "fs/mime.h"

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <unordered_map>

#include "fs/dir.h"
#include "fs/fmt.h"

namespace burrow::fs {

namespace {

std::string env(const char* k, const char* def) {
    const char* v = std::getenv(k);
    return v && *v ? v : def;
}

std::string home() { return env("HOME", "/"); }

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::vector<std::string> dataDirs() {
    std::vector<std::string> d{env("XDG_DATA_HOME", (home() + "/.local/share").c_str())};
    for (auto& x : split(env("XDG_DATA_DIRS", "/usr/local/share:/usr/share"), ':')) d.push_back(x);
    d.push_back(home() + "/.local/share/flatpak/exports/share");
    d.push_back("/var/lib/flatpak/exports/share");
    return d;
}

struct Globs {
    std::unordered_map<std::string, std::string> ext;      // "pdf" -> application/pdf
    std::unordered_map<std::string, std::string> literal;  // "Makefile" -> text/x-makefile
    std::vector<std::pair<std::string, std::string>> patterns;
};

Globs& globs() {
    static Globs g;
    static std::once_flag once;
    std::call_once(once, [] {
        for (auto& dir : dataDirs()) {
            std::ifstream in(dir + "/mime/globs2");
            std::string line;
            while (std::getline(in, line)) {
                if (line.empty() || line[0] == '#') continue;
                auto f = split(line, ':');
                if (f.size() < 3) continue;
                const std::string& mime = f[1];
                std::string pat = f[2];
                bool cs = f.size() > 3 && f[3].find("cs") != std::string::npos;
                if (pat.rfind("*.", 0) == 0 && pat.find_first_of("*?[", 2) == std::string::npos) {
                    std::string e = pat.substr(2);
                    if (!cs)
                        for (char& c : e) c = char(std::tolower((unsigned char)c));
                    g.ext.emplace(e, mime);  // globs2 is sorted by weight: first wins
                } else if (pat.find_first_of("*?[") == std::string::npos) {
                    g.literal.emplace(pat, mime);
                } else {
                    g.patterns.emplace_back(pat, mime);
                }
            }
        }
    });
    return g;
}

bool globMatch(const char* p, const char* s) {
    if (!*p) return !*s;
    if (*p == '*') return globMatch(p + 1, s) || (*s && globMatch(p, s + 1));
    if (*s && (*p == '?' || std::tolower((unsigned char)*p) == std::tolower((unsigned char)*s))) return globMatch(p + 1, s + 1);
    return false;
}

}  // namespace

std::string mimeForName(const std::string& name) {
    Globs& g = globs();
    auto lit = g.literal.find(name);
    if (lit != g.literal.end()) return lit->second;
    // Longest extension first: "x.tar.gz" -> "tar.gz" before "gz".
    for (size_t d = name.find('.'); d != std::string::npos; d = name.find('.', d + 1)) {
        if (d + 1 >= name.size()) break;
        std::string e = name.substr(d + 1);
        auto it = g.ext.find(e);
        if (it == g.ext.end()) {
            for (char& c : e) c = char(std::tolower((unsigned char)c));
            it = g.ext.find(e);
        }
        if (it != g.ext.end()) return it->second;
    }
    for (auto& [pat, mime] : g.patterns)
        if (globMatch(pat.c_str(), name.c_str())) return mime;
    return "";
}

std::string mimeForPath(const std::string& path, bool isDir) {
    if (isDir) return "inode/directory";
    std::string m = mimeForName(baseName(path));
    if (!m.empty()) return m;
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "application/octet-stream";
    char buf[512];
    ssize_t n = read(fd, buf, sizeof buf);
    close(fd);
    if (n <= 0) return "text/plain";  // empty files open as text
    if (n >= 4 && !std::memcmp(buf, "\x7f" "ELF", 4)) return "application/x-executable";
    if (n >= 2 && buf[0] == '#' && buf[1] == '!') return "application/x-shellscript";
    for (ssize_t i = 0; i < n; ++i)
        if (buf[i] == 0) return "application/octet-stream";
    return "text/plain";
}

std::string mimeDescription(const std::string& mime) {
    static std::mutex mu;
    static std::unordered_map<std::string, std::string> cache;
    std::lock_guard<std::mutex> lk(mu);
    auto it = cache.find(mime);
    if (it != cache.end()) return it->second;
    std::string out;
    for (auto& dir : dataDirs()) {
        std::ifstream in(dir + "/mime/" + mime + ".xml");
        if (!in) continue;
        std::string xml((std::istreambuf_iterator<char>(in)), {});
        size_t p = 0;
        while ((p = xml.find("<comment", p)) != std::string::npos) {
            size_t close = xml.find('>', p);
            if (close == std::string::npos) break;
            bool localized = xml.compare(p, close - p, "<comment") != 0 && xml.find("xml:lang", p) < close;
            size_t end = xml.find("</comment>", close);
            if (!localized && end != std::string::npos) {
                out = xml.substr(close + 1, end - close - 1);
                break;
            }
            p = close;
        }
        if (!out.empty()) break;
    }
    if (out.empty()) {
        if (mime == "inode/directory") out = "Folder";
        else if (mime.empty()) out = "File";
        else out = mime;
    }
    if (!out.empty()) out[0] = char(std::toupper((unsigned char)out[0]));
    cache[mime] = out;
    return out;
}

FileKind kindFor(const std::string& name, bool isDir) {
    if (isDir) return FileKind::Folder;
    std::string e = extensionOf(name);
    static const std::map<std::string, FileKind> m = {
        {"txt", FileKind::Text}, {"md", FileKind::Text}, {"log", FileKind::Text}, {"rst", FileKind::Text},
        {"pdf", FileKind::Pdf},
        {"doc", FileKind::Document}, {"docx", FileKind::Document}, {"odt", FileKind::Document}, {"rtf", FileKind::Document}, {"epub", FileKind::Document},
        {"xls", FileKind::Spreadsheet}, {"xlsx", FileKind::Spreadsheet}, {"ods", FileKind::Spreadsheet}, {"csv", FileKind::Spreadsheet},
        {"ppt", FileKind::Presentation}, {"pptx", FileKind::Presentation}, {"odp", FileKind::Presentation}, {"key", FileKind::Presentation},
        {"ttf", FileKind::Font}, {"otf", FileKind::Font}, {"woff", FileKind::Font}, {"woff2", FileKind::Font},
        {"iso", FileKind::DiskImage}, {"img", FileKind::DiskImage}, {"qcow2", FileKind::DiskImage}, {"vdi", FileKind::DiskImage},
        {"appimage", FileKind::Executable}, {"exe", FileKind::Executable}, {"msi", FileKind::Executable}, {"run", FileKind::Executable},
        {"bin", FileKind::Executable}, {"apk", FileKind::Archive}, {"deb", FileKind::Archive}, {"rpm", FileKind::Archive},
    };
    auto it = m.find(e);
    if (it != m.end()) return it->second;
    static const char* img[] = {"png", "jpg", "jpeg", "gif", "bmp", "webp", "svg", "tif", "tiff", "heic", "avif", "ico", "psd", "xcf", "kra", "jxl", "raw", "cr2", "nef", "dng"};
    static const char* vid[] = {"mp4", "mkv", "webm", "avi", "mov", "wmv", "flv", "m4v", "mpg", "mpeg", "3gp", "ts", "ogv"};
    static const char* aud[] = {"mp3", "flac", "wav", "ogg", "opus", "m4a", "aac", "wma", "aiff", "mid", "midi"};
    static const char* arc[] = {"zip", "rar", "7z", "tar", "gz", "tgz", "bz2", "xz", "zst", "lz4", "cab", "jar"};
    static const char* code[] = {"c", "h", "cpp", "hpp", "cc", "cs", "java", "kt", "py", "js", "mjs", "ts", "tsx", "jsx", "rs", "go", "rb", "php",
                                 "swift", "lua", "sh", "fish", "zsh", "sql", "html", "css", "scss", "json", "yaml", "yml", "toml", "xml",
                                 "gradle", "cmake", "dart", "vue", "svelte", "zig", "ini", "conf", "desktop", "service"};
    for (auto* x : img) if (e == x) return FileKind::Image;
    for (auto* x : vid) if (e == x) return FileKind::Video;
    for (auto* x : aud) if (e == x) return FileKind::Audio;
    for (auto* x : arc) if (e == x) return FileKind::Archive;
    for (auto* x : code) if (e == x) return FileKind::Code;
    if (name == "Makefile" || name == "CMakeLists.txt" || name == "Dockerfile" || name == "PKGBUILD") return FileKind::Code;
    if (name == "README" || name == "LICENSE" || name == "COPYING") return FileKind::Text;
    return FileKind::Other;
}

const char* kindLabel(FileKind k) {
    switch (k) {
        case FileKind::Folder: return "Folder";
        case FileKind::Text: return "Text";
        case FileKind::Code: return "Code";
        case FileKind::Image: return "Image";
        case FileKind::Video: return "Video";
        case FileKind::Audio: return "Audio";
        case FileKind::Archive: return "Archive";
        case FileKind::Pdf: return "PDF";
        case FileKind::Document: return "Document";
        case FileKind::Spreadsheet: return "Spreadsheet";
        case FileKind::Presentation: return "Presentation";
        case FileKind::Executable: return "Program";
        case FileKind::Font: return "Font";
        case FileKind::DiskImage: return "Disk image";
        case FileKind::Other: return "File";
    }
    return "File";
}

// ---------------- desktop apps ----------------

namespace {

struct AppDb {
    bool loaded = false;
    std::map<std::string, DesktopApp> byId;
    std::map<std::string, std::vector<std::string>> defaults;  // mime -> [desktop ids]
    std::map<std::string, std::vector<std::string>> added;
};

std::mutex gAppMu;
AppDb gApps;

bool parseDesktop(const std::string& path, const std::string& id, DesktopApp& app) {
    std::ifstream in(path);
    std::string line;
    bool inMain = false, hidden = false;
    std::string type;
    while (std::getline(in, line)) {
        if (!line.empty() && line[0] == '[') {
            inMain = line == "[Desktop Entry]";
            continue;
        }
        if (!inMain) continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "Name") app.name = v;
        else if (k == "Exec") app.exec = v;
        else if (k == "Icon") app.icon = v;
        else if (k == "Terminal") app.terminal = v == "true";
        else if (k == "MimeType") app.mimes = split(v, ';');
        else if (k == "Type") type = v;
        else if ((k == "NoDisplay" || k == "Hidden") && v == "true") hidden = k == "Hidden" ? true : hidden;
    }
    app.id = id;
    return type == "Application" && !hidden && !app.exec.empty();
}

void loadMimeapps(const std::string& file, AppDb& db, bool userLevel) {
    std::ifstream in(file);
    std::string line, section;
    while (std::getline(in, line)) {
        if (!line.empty() && line[0] == '[') {
            section = line;
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string mime = line.substr(0, eq);
        auto ids = split(line.substr(eq + 1), ';');
        if (section == "[Default Applications]") {
            auto& v = db.defaults[mime];
            if (userLevel || v.empty()) v.insert(v.begin(), ids.begin(), ids.end());
        } else if (section == "[Added Associations]") {
            auto& v = db.added[mime];
            v.insert(v.end(), ids.begin(), ids.end());
        }
    }
}

void ensureApps() {
    if (gApps.loaded) return;
    AppDb db;
    auto dirs = dataDirs();
    // Later data dirs have lower priority: walk from lowest to highest so higher ones overwrite.
    for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) {
        std::string base = *it + "/applications";
        std::vector<std::string> stack{""};
        while (!stack.empty()) {
            std::string rel = stack.back();
            stack.pop_back();
            DIR* d = opendir((base + "/" + rel).c_str());
            if (!d) continue;
            while (dirent* de = readdir(d)) {
                std::string n = de->d_name;
                if (n == "." || n == "..") continue;
                std::string r = rel.empty() ? n : rel + "/" + n;
                if (de->d_type == DT_DIR) {
                    stack.push_back(r);
                    continue;
                }
                if (n.size() < 9 || n.compare(n.size() - 8, 8, ".desktop") != 0) continue;
                std::string id = r;
                std::replace(id.begin(), id.end(), '/', '-');
                DesktopApp app;
                if (parseDesktop(base + "/" + r, id, app)) db.byId[id] = app;
                else db.byId.erase(id);
            }
            closedir(d);
        }
    }
    std::string cfg = env("XDG_CONFIG_HOME", (home() + "/.config").c_str());
    for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) loadMimeapps(*it + "/applications/mimeapps.list", db, false);
    loadMimeapps("/etc/xdg/mimeapps.list", db, false);
    std::string desk = env("XDG_CURRENT_DESKTOP", "");
    for (auto& dname : split(desk, ':')) {
        std::string l = dname;
        for (char& c : l) c = char(std::tolower((unsigned char)c));
        loadMimeapps(cfg + "/" + l + "-mimeapps.list", db, true);
    }
    loadMimeapps(cfg + "/mimeapps.list", db, true);
    db.loaded = true;
    gApps = std::move(db);
}

}  // namespace

void reloadApps() {
    std::lock_guard<std::mutex> lk(gAppMu);
    gApps = AppDb();
}

std::vector<DesktopApp> allApps() {
    std::lock_guard<std::mutex> lk(gAppMu);
    ensureApps();
    std::vector<DesktopApp> v;
    for (auto& [id, a] : gApps.byId) v.push_back(a);
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return naturalCompare(a.name, b.name) < 0; });
    return v;
}

std::vector<DesktopApp> appsForMime(const std::string& mime) {
    std::lock_guard<std::mutex> lk(gAppMu);
    ensureApps();
    std::vector<DesktopApp> out;
    auto push = [&](const std::string& id) {
        auto it = gApps.byId.find(id);
        if (it == gApps.byId.end()) return;
        for (auto& a : out)
            if (a.id == id) return;
        out.push_back(it->second);
    };
    std::vector<std::string> mimes{mime};
    if (mime.rfind("text/", 0) == 0 && mime != "text/plain") mimes.push_back("text/plain");
    for (auto& m : mimes) {
        if (auto d = gApps.defaults.find(m); d != gApps.defaults.end())
            for (auto& id : d->second) push(id);
        if (auto d = gApps.added.find(m); d != gApps.added.end())
            for (auto& id : d->second) push(id);
        for (auto& [id, a] : gApps.byId)
            if (std::find(a.mimes.begin(), a.mimes.end(), m) != a.mimes.end()) push(id);
    }
    return out;
}

bool defaultAppFor(const std::string& mime, DesktopApp& out) {
    auto v = appsForMime(mime);
    if (v.empty()) return false;
    out = v[0];
    return true;
}

bool setDefaultApp(const std::string& mime, const std::string& id, std::string& err) {
    std::string cfg = env("XDG_CONFIG_HOME", (home() + "/.config").c_str()) + "/mimeapps.list";
    std::ifstream in(cfg);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);
    in.close();
    bool inDefaults = false, done = false;
    size_t sectionEnd = std::string::npos;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (!lines[i].empty() && lines[i][0] == '[') {
            if (inDefaults && sectionEnd == std::string::npos) sectionEnd = i;
            inDefaults = lines[i] == "[Default Applications]";
            continue;
        }
        if (inDefaults && lines[i].rfind(mime + "=", 0) == 0) {
            lines[i] = mime + "=" + id + ";";
            done = true;
        }
    }
    if (!done) {
        bool hasSection = std::find(lines.begin(), lines.end(), "[Default Applications]") != lines.end();
        if (!hasSection) {
            lines.push_back("[Default Applications]");
            lines.push_back(mime + "=" + id + ";");
        } else {
            size_t at = sectionEnd == std::string::npos ? lines.size() : sectionEnd;
            lines.insert(lines.begin() + long(at), mime + "=" + id + ";");
        }
    }
    std::string tmp = cfg + ".burrow-tmp";
    std::ofstream o(tmp);
    for (auto& l : lines) o << l << "\n";
    o.close();
    if (!o || std::rename(tmp.c_str(), cfg.c_str()) != 0) {
        err = "Could not write " + cfg;
        return false;
    }
    reloadApps();
    return true;
}

std::vector<std::string> buildExecArgs(const DesktopApp& app, const std::vector<std::string>& paths) {
    // Tokenize with the desktop entry quoting rules (double quotes, backslash escapes).
    std::vector<std::string> toks;
    std::string cur;
    bool q = false, any = false;
    for (size_t i = 0; i < app.exec.size(); ++i) {
        char c = app.exec[i];
        if (q && c == '\\' && i + 1 < app.exec.size()) {
            cur.push_back(app.exec[++i]);
        } else if (c == '"') {
            q = !q;
            any = true;
        } else if (!q && c == ' ') {
            if (!cur.empty() || any) toks.push_back(cur);
            cur.clear();
            any = false;
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty() || any) toks.push_back(cur);
    std::vector<std::string> argv;
    bool used = false;
    for (auto& t : toks) {
        if (t == "%F" || t == "%U") {
            for (auto& p : paths) argv.push_back(t == "%U" ? toFileUri(p) : p);
            used = true;
        } else if (t == "%f" || t == "%u") {
            if (!paths.empty()) argv.push_back(t == "%u" ? toFileUri(paths[0]) : paths[0]);
            used = true;
        } else if (t == "%i") {
            if (!app.icon.empty()) {
                argv.push_back("--icon");
                argv.push_back(app.icon);
            }
        } else if (t == "%c") {
            argv.push_back(app.name);
        } else if (t == "%k" || t == "%d" || t == "%D" || t == "%n" || t == "%N" || t == "%v" || t == "%m") {
            continue;
        } else {
            std::string s;
            for (size_t i = 0; i < t.size(); ++i) {
                if (t[i] == '%' && i + 1 < t.size()) {
                    char f = t[++i];
                    if (f == '%') s.push_back('%');
                    else if ((f == 'f' || f == 'u') && !paths.empty()) {
                        s += f == 'u' ? toFileUri(paths[0]) : paths[0];
                        used = true;
                    }
                } else {
                    s.push_back(t[i]);
                }
            }
            argv.push_back(s);
        }
    }
    if (!used && !paths.empty()) argv.insert(argv.end(), paths.begin(), paths.end());
    return argv;
}

}  // namespace burrow::fs
