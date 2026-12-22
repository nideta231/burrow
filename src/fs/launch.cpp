#include "fs/launch.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

#include "fs/fmt.h"

namespace burrow::fs {

namespace {
std::vector<char*> cargv(const std::vector<std::string>& argv) {
    std::vector<char*> v;
    for (auto& a : argv) v.push_back(const_cast<char*>(a.c_str()));
    v.push_back(nullptr);
    return v;
}
}  // namespace

bool haveProgram(const std::string& name) {
    if (name.find('/') != std::string::npos) return access(name.c_str(), X_OK) == 0;
    const char* p = std::getenv("PATH");
    std::string path = p ? p : "/usr/local/bin:/usr/bin:/bin";
    size_t a = 0;
    while (a <= path.size()) {
        size_t b = path.find(':', a);
        if (b == std::string::npos) b = path.size();
        std::string cand = path.substr(a, b - a) + "/" + name;
        if (b > a && access(cand.c_str(), X_OK) == 0) return true;
        a = b + 1;
    }
    return false;
}

bool spawnDetached(const std::vector<std::string>& argv, const std::string& cwd, std::string& err) {
    if (argv.empty()) {
        err = "Nothing to run";
        return false;
    }
    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC) != 0) {
        err = std::strerror(errno);
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        err = std::strerror(errno);
        return false;
    }
    if (pid == 0) {
        setsid();
        if (fork() != 0) _exit(0);
        int devnull = open("/dev/null", O_RDWR);
        dup2(devnull, 0);
        dup2(devnull, 1);
        dup2(devnull, 2);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) (void)!chdir("/");
        signal(SIGPIPE, SIG_DFL);
        auto v = cargv(argv);
        execvp(v[0], v.data());
        int e = errno;
        (void)!write(pipefd[1], &e, sizeof e);
        _exit(127);
    }
    close(pipefd[1]);
    waitpid(pid, nullptr, 0);
    int childErr = 0;
    ssize_t n = read(pipefd[0], &childErr, sizeof childErr);  // EOF (0) = exec succeeded
    close(pipefd[0]);
    if (n == sizeof childErr) {
        err = "Could not start " + argv[0] + ": " + std::strerror(childErr);
        return false;
    }
    return true;
}

int runCapture(const std::vector<std::string>& argv, std::string& output, const std::string& cwd) {
    output.clear();
    int p[2];
    if (pipe2(p, O_CLOEXEC) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        dup2(p[1], 1);
        dup2(p[1], 2);
        int devnull = open("/dev/null", O_RDONLY);
        dup2(devnull, 0);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
        auto v = cargv(argv);
        execvp(v[0], v.data());
        _exit(127);
    }
    close(p[1]);
    char buf[4096];
    ssize_t n;
    while ((n = read(p[0], buf, sizeof buf)) > 0)
        if (output.size() < 65536) output.append(buf, size_t(n));
    close(p[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    if (WIFEXITED(st)) return WEXITSTATUS(st) == 127 ? -1 : WEXITSTATUS(st);
    return -1;
}

bool openWith(const DesktopApp& app, const std::vector<std::string>& paths, std::string& err) {
    std::vector<std::string> argv = buildExecArgs(app, paths);
    if (app.terminal) {
        std::string t = terminalName();
        if (t.empty()) {
            err = app.name + " needs a terminal, and none was found";
            return false;
        }
        argv.insert(argv.begin(), {t, "-e"});
    }
    std::string cwd = paths.empty() ? "" : parentPath(paths[0]);
    return spawnDetached(argv, cwd, err);
}

bool openPath(const std::string& path, bool isDir, std::string& err) {
    std::string mime = mimeForPath(path, isDir);
    DesktopApp app;
    if (defaultAppFor(mime, app)) return openWith(app, {path}, err);
    if (haveProgram("xdg-open")) return spawnDetached({"xdg-open", path}, parentPath(path), err);
    err = "No app is set to open " + mimeDescription(mime) + " files";
    return false;
}

std::string terminalName() {
    if (const char* t = std::getenv("TERMINAL"); t && *t && haveProgram(t)) return t;
    std::string desk = std::getenv("XDG_CURRENT_DESKTOP") ? std::getenv("XDG_CURRENT_DESKTOP") : "";
    std::vector<std::string> order;
    if (desk.find("KDE") != std::string::npos) order = {"konsole"};
    else if (desk.find("GNOME") != std::string::npos) order = {"kgx", "gnome-terminal", "ptyxis"};
    else if (desk.find("XFCE") != std::string::npos) order = {"xfce4-terminal"};
    for (const char* t : {"konsole", "kgx", "ptyxis", "gnome-terminal", "xfce4-terminal", "alacritty", "kitty", "foot",
                          "wezterm", "tilix", "terminator", "lxterminal", "mate-terminal", "xterm"})
        order.push_back(t);
    for (auto& t : order)
        if (haveProgram(t)) return t;
    return "";
}

bool openTerminal(const std::string& dir, std::string& err) {
    std::string t = terminalName();
    if (t.empty()) {
        err = "No terminal app found (set $TERMINAL)";
        return false;
    }
    std::vector<std::string> argv{t};
    if (t == "konsole") argv = {t, "--workdir", dir};
    else if (t == "gnome-terminal" || t == "xfce4-terminal" || t == "mate-terminal" || t == "tilix")
        argv = {t, "--working-directory=" + dir};
    else if (t == "kitty") argv = {t, "--directory", dir};
    else if (t == "wezterm") argv = {t, "start", "--cwd", dir};
    else if (t == "alacritty") argv = {t, "--working-directory", dir};
    else if (t == "foot") argv = {t, "--working-directory=" + dir};
    return spawnDetached(argv, dir, err);
}

}  // namespace burrow::fs
