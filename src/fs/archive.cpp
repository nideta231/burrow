#include "fs/archive.h"

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "fs/fmt.h"
#include "fs/launch.h"

namespace burrow::fs {

namespace {

bool endsWith(const std::string& s, const std::string& suf) {
    if (s.size() < suf.size()) return false;
    for (size_t i = 0; i < suf.size(); ++i)
        if (std::tolower((unsigned char)s[s.size() - suf.size() + i]) != suf[i]) return false;
    return true;
}

// Runs argv in cwd; polls `cancel` and kills the tool when it flips.
int runCancellable(const std::vector<std::string>& argv, const std::string& cwd, const std::atomic<bool>* cancel,
                   std::string& output) {
    int p[2];
    if (pipe(p) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        setpgid(0, 0);
        dup2(p[1], 1);
        dup2(p[1], 2);
        close(p[0]);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
        std::vector<char*> v;
        for (auto& a : argv) v.push_back(const_cast<char*>(a.c_str()));
        v.push_back(nullptr);
        execvp(v[0], v.data());
        _exit(127);
    }
    close(p[1]);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    int st = 0;
    char buf[2048];
    for (;;) {
        ssize_t n;
        while ((n = read(p[0], buf, sizeof buf)) > 0)
            if (output.size() < 32768) output.append(buf, size_t(n));
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid) break;
        if (cancel && *cancel) {
            kill(-pid, SIGTERM);
            waitpid(pid, &st, 0);
            close(p[0]);
            return -2;
        }
        usleep(30 * 1000);
    }
    close(p[0]);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

std::string lastLine(const std::string& out) {
    std::string s = out;
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    size_t nl = s.rfind('\n');
    return nl == std::string::npos ? s : s.substr(nl + 1);
}

}  // namespace

bool isArchive(const std::string& name) {
    for (const char* e : {".zip", ".tar", ".tar.gz", ".tgz", ".tar.xz", ".txz", ".tar.bz2", ".tbz2", ".tar.zst", ".7z",
                          ".rar", ".gz", ".xz", ".bz2", ".zst", ".cab", ".iso", ".jar", ".apk", ".deb", ".rpm", ".cpio"})
        if (endsWith(name, e)) return true;
    return false;
}

std::vector<std::string> archiveFormats() {
    std::vector<std::string> f;
    bool bsd = haveProgram("bsdtar"), tar = haveProgram("tar");
    if (bsd || haveProgram("zip")) f.push_back("zip");
    if (bsd || tar) {
        f.push_back("tar.gz");
        f.push_back("tar.xz");
        if (bsd || haveProgram("zstd")) f.push_back("tar.zst");
    }
    if (haveProgram("7z") || haveProgram("7za")) f.push_back("7z");
    return f;
}

bool extractArchive(const std::string& archive, const std::string& destDir, std::string& outPath,
                    const std::atomic<bool>* cancel, std::string& err) {
    std::string name = baseName(archive);
    std::string stem = stemOf(name);
    if (stem.empty() || stem == name) stem = name + ".d";
    // Extract into a temporary folder first, then decide the final shape.
    std::string tmp = joinPath(destDir, ".burrow-extract-" + std::to_string(getpid()) + "-" + stem);
    if (mkdir(tmp.c_str(), 0755) != 0) {
        err = "Cannot write in " + baseName(destDir) + ": " + std::strerror(errno);
        return false;
    }
    std::vector<std::string> argv;
    bool zip = endsWith(name, ".zip") || endsWith(name, ".jar") || endsWith(name, ".apk");
    bool sevenZ = endsWith(name, ".7z") || endsWith(name, ".rar");
    if (haveProgram("bsdtar") && !(sevenZ && (haveProgram("7z") || haveProgram("7za")))) argv = {"bsdtar", "-xf", archive, "-C", tmp};
    else if (sevenZ && haveProgram("7z")) argv = {"7z", "x", "-y", "-o" + tmp, archive};
    else if (sevenZ && haveProgram("7za")) argv = {"7za", "x", "-y", "-o" + tmp, archive};
    else if (zip && haveProgram("unzip")) argv = {"unzip", "-q", archive, "-d", tmp};
    else if (haveProgram("tar")) argv = {"tar", "-xf", archive, "-C", tmp};
    if (argv.empty()) {
        rmdir(tmp.c_str());
        err = "No extract tool found: install libarchive (bsdtar), unzip or 7zip";
        return false;
    }
    std::string out;
    int rc = runCancellable(argv, "", cancel, out);
    if (rc != 0) {
        std::string e2;
        std::string cmd = "rm";
        runCapture({"rm", "-rf", tmp}, e2);
        err = rc == -2 ? "Cancelled" : "Could not extract " + name + (out.empty() ? "" : ": " + lastLine(out));
        return false;
    }
    // One top-level folder inside? Use it directly instead of nesting photos/photos/.
    std::vector<std::string> top;
    if (DIR* d = opendir(tmp.c_str())) {
        while (dirent* de = readdir(d))
            if (std::strcmp(de->d_name, ".") && std::strcmp(de->d_name, "..")) top.push_back(de->d_name);
        closedir(d);
    }
    std::string finalName;
    std::string from;
    if (top.size() == 1 && isDirectory(joinPath(tmp, top[0]))) {
        finalName = uniqueName(destDir, top[0]);
        from = joinPath(tmp, top[0]);
    } else {
        finalName = uniqueName(destDir, stem);
        from = tmp;
    }
    outPath = joinPath(destDir, finalName);
    if (rename(from.c_str(), outPath.c_str()) != 0) {
        err = std::strerror(errno);
        return false;
    }
    if (from != tmp) rmdir(tmp.c_str());
    return true;
}

bool compressPaths(const std::vector<std::string>& sources, const std::string& target,
                   const std::atomic<bool>* cancel, std::string& err) {
    if (sources.empty()) return false;
    std::string cwd = parentPath(sources[0]);
    std::vector<std::string> names;
    for (auto& s : sources) {
        if (parentPath(s) != cwd) {
            err = "Pick items from one folder to compress them together";
            return false;
        }
        names.push_back(baseName(s));
    }
    std::vector<std::string> argv;
    if (endsWith(target, ".7z")) {
        argv = {haveProgram("7z") ? "7z" : "7za", "a", "-y", target};
    } else if (haveProgram("bsdtar")) {
        argv = {"bsdtar", "-a", "-cf", target};
    } else if (endsWith(target, ".zip") && haveProgram("zip")) {
        argv = {"zip", "-qr", target};
    } else if (haveProgram("tar")) {
        argv = {"tar", "-caf", target};
    }
    if (argv.empty()) {
        err = "No archive tool found: install libarchive (bsdtar), zip or 7zip";
        return false;
    }
    argv.push_back("--");
    if (argv[0] == "zip" || argv[0] == "7z" || argv[0] == "7za") argv.pop_back();
    for (auto& n : names) argv.push_back(n);
    std::string out;
    int rc = runCancellable(argv, cwd, cancel, out);
    if (rc != 0) {
        unlink(target.c_str());
        err = rc == -2 ? "Cancelled" : "Could not create " + baseName(target) + (out.empty() ? "" : ": " + lastLine(out));
        return false;
    }
    return true;
}

}  // namespace burrow::fs
