#include "index/service.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <sstream>
#include <thread>
#include <vector>

namespace burrow {

std::string socketPath() { return runtimeDir() + "/index.sock"; }

std::string escapeField(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\t') o += "\\t";
        else o.push_back(c);
    }
    return o;
}

std::string unescapeField(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            o.push_back(n == 'n' ? '\n' : n == 't' ? '\t' : n);
        } else {
            o.push_back(s[i]);
        }
    }
    return o;
}

std::string sortName(SortKey k) {
    switch (k) {
        case SortKey::Relevance: return "relevance";
        case SortKey::Name: return "name";
        case SortKey::Path: return "path";
        case SortKey::Size: return "size";
        case SortKey::Modified: return "modified";
        case SortKey::Kind: return "kind";
    }
    return "relevance";
}

SortKey sortFromName(const std::string& s) {
    if (s == "name") return SortKey::Name;
    if (s == "path") return SortKey::Path;
    if (s == "size") return SortKey::Size;
    if (s == "modified") return SortKey::Modified;
    if (s == "kind") return SortKey::Kind;
    return SortKey::Relevance;
}

namespace {

std::vector<std::string> splitTabs(const std::string& s) {
    std::vector<std::string> out;
    size_t a = 0;
    for (;;) {
        size_t b = s.find('\t', a);
        out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return out;
}

bool writeAll(int fd, const std::string& s) {
    size_t off = 0;
    while (off < s.size()) {
        ssize_t n = send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
        if (n <= 0) return false;
        off += size_t(n);
    }
    return true;
}

std::atomic<bool> gQuit{false};
int gListen = -1;

void serveClient(Engine& eng, int fd) {
    std::string buf;
    char tmp[4096];
    for (;;) {
        size_t nl;
        while ((nl = buf.find('\n')) == std::string::npos) {
            ssize_t n = recv(fd, tmp, sizeof tmp, 0);
            if (n <= 0) {
                ::close(fd);
                return;
            }
            buf.append(tmp, size_t(n));
        }
        std::string line = buf.substr(0, nl);
        buf.erase(0, nl + 1);
        std::vector<std::string> f = splitTabs(line);
        std::string head = f[0];
        std::istringstream hs(head);
        std::string cmd;
        hs >> cmd;
        std::string out;
        if (cmd == "SEARCH" && f.size() >= 3) {
            std::string sort;
            int desc = 0;
            size_t offset = 0, limit = 200;
            hs >> sort >> desc >> offset >> limit;
            Page p = eng.search(unescapeField(f[2]), sortFromName(sort), desc != 0, offset, std::min<size_t>(limit, 100000),
                                unescapeField(f[1]));
            char hdr[128];
            std::snprintf(hdr, sizeof hdr, "OK %llu %zu %.3f %d\t", (unsigned long long)p.total, p.rows.size(), p.ms,
                          int(p.fuzzy));
            out = hdr + escapeField(p.error) + "\n";
            for (const Row& r : p.rows) {
                char pre[96];
                std::snprintf(pre, sizeof pre, "%u\t%llu\t%u\t%d\t", unsigned(r.flags), (unsigned long long)r.size,
                              r.mtime, r.score);
                out += pre;
                out += escapeField(r.path);
                out.push_back('\n');
            }
        } else if (cmd == "CONTENT" && f.size() >= 3) {
            std::atomic<bool> cancel{false};
            uint64_t scanned = 0;
            eng.content(unescapeField(f[2]), unescapeField(f[1]), cancel,
                        [&](ContentHit&& h) {
                            std::string row = "C\t" + std::to_string(h.line) + "\t" + escapeField(h.path) + "\t" +
                                              escapeField(h.snippet) + "\n";
                            if (!writeAll(fd, row)) cancel = true;
                        },
                        &scanned);
            out = "DONE " + std::to_string(scanned) + "\n";
        } else if (cmd == "STATUS") {
            EngineStatus s = eng.status();
            std::string roots;
            for (auto& r : s.roots) roots += (roots.empty() ? "" : ";") + escapeField(r);
            char b[512];
            std::snprintf(b, sizeof b,
                          "STATUS entries=%llu files=%llu folders=%llu memory=%llu scanning=%d scanned=%llu "
                          "last_sweep=%u snapshot=%u watches=%d pid=%d\t",
                          (unsigned long long)s.entries, (unsigned long long)s.files, (unsigned long long)s.folders,
                          (unsigned long long)s.memoryBytes, int(s.scanning), (unsigned long long)s.scanned,
                          s.lastSweep, s.snapshotTime, s.watches, int(getpid()));
            out = std::string(b) + roots + "\n";
        } else if (cmd == "TOUCH" && f.size() >= 2) {
            eng.touch(unescapeField(f[1]));
            out = "OK\n";
        } else if (cmd == "REBUILD") {
            eng.rebuild();
            out = "OK\n";
        } else if (cmd == "QUIT") {
            writeAll(fd, "OK\n");
            gQuit = true;
            if (gListen >= 0) shutdown(gListen, SHUT_RDWR);
            ::close(fd);
            return;
        } else {
            out = "ERR unknown request\n";
        }
        if (!writeAll(fd, out)) {
            ::close(fd);
            return;
        }
    }
}

void onSignal(int) {
    gQuit = true;
    if (gListen >= 0) shutdown(gListen, SHUT_RDWR);
}

}  // namespace

int runDaemon(bool foreground) {
    std::string path = socketPath();
    // Already running? Then this one is not needed.
    {
        IndexClient probe;
        std::string err;
        if (probe.connect(false, err)) {
            std::fprintf(stderr, "burrow: index service already running\n");
            return 0;
        }
    }
    if (!foreground) {
        pid_t pid = fork();
        if (pid < 0) return 1;
        if (pid > 0) return 0;
        setsid();
        if (fork() > 0) _exit(0);
        int devnull = open("/dev/null", O_RDWR);
        dup2(devnull, 0);
        dup2(devnull, 1);
        std::string log = cacheDir() + "/daemon.log";
        int lf = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        dup2(lf >= 0 ? lf : devnull, 2);
    }
    unlink(path.c_str());
    gListen = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path.c_str());
    if (bind(gListen, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(gListen, 16) != 0) {
        std::fprintf(stderr, "burrow: cannot listen on %s: %s\n", path.c_str(), std::strerror(errno));
        return 1;
    }
    chmod(path.c_str(), 0600);
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    signal(SIGPIPE, SIG_IGN);

    Engine eng(loadEngineConfig());
    eng.start();
    std::fprintf(stderr, "burrow: index service on %s (pid %d)\n", path.c_str(), int(getpid()));
    while (!gQuit) {
        int c = accept4(gListen, nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) {
            if (gQuit) break;
            if (errno == EINTR) continue;
            usleep(10000);
            continue;
        }
        std::thread([&eng, c] { serveClient(eng, c); }).detach();
    }
    ::close(gListen);
    unlink(path.c_str());
    eng.stop();
    return 0;
}

// ---------------- client ----------------

IndexClient::~IndexClient() { close(); }

void IndexClient::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    buf_.clear();
}

namespace {
int dialSocket() {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::snprintf(addr.sun_path, sizeof addr.sun_path, "%s", socketPath().c_str());
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

std::string selfExe() {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return "burrow";
    buf[n] = 0;
    return buf;
}
}  // namespace

bool IndexClient::connect(bool spawn, std::string& err) {
    close();
    fd_ = dialSocket();
    if (fd_ >= 0) return true;
    if (!spawn) {
        err = "index service not running";
        return false;
    }
    pid_t pid = fork();
    if (pid == 0) {
        std::string exe = selfExe();
        execl(exe.c_str(), exe.c_str(), "daemon", (char*)nullptr);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);  // the daemon double-forks; the first child exits at once
    for (int i = 0; i < 60 && fd_ < 0; ++i) {
        usleep(50 * 1000);
        fd_ = dialSocket();
    }
    if (fd_ < 0) err = "could not start the index service";
    return fd_ >= 0;
}

bool IndexClient::sendLine(const std::string& line) { return fd_ >= 0 && writeAll(fd_, line + "\n"); }

bool IndexClient::readLine(std::string& line) {
    char tmp[65536];
    size_t nl;
    while ((nl = buf_.find('\n')) == std::string::npos) {
        ssize_t n = recv(fd_, tmp, sizeof tmp, 0);
        if (n <= 0) {
            close();
            return false;
        }
        buf_.append(tmp, size_t(n));
    }
    line = buf_.substr(0, nl);
    buf_.erase(0, nl + 1);
    return true;
}

bool IndexClient::search(const std::string& query, SortKey sort, bool desc, size_t offset, size_t limit,
                         const std::string& scope, Page& out, std::string& err) {
    out = Page();
    char head[128];
    std::snprintf(head, sizeof head, "SEARCH %s %d %zu %zu", sortName(sort).c_str(), int(desc), offset, limit);
    if (!sendLine(std::string(head) + "\t" + escapeField(scope) + "\t" + escapeField(query))) {
        err = "index service went away";
        return false;
    }
    std::string line;
    if (!readLine(line) || line.rfind("OK ", 0) != 0) {
        err = "index service went away";
        return false;
    }
    std::vector<std::string> f = splitTabs(line);
    unsigned long long total = 0;
    size_t count = 0;
    int fuzzy = 0;
    std::sscanf(f[0].c_str(), "OK %llu %zu %lf %d", &total, &count, &out.ms, &fuzzy);
    out.total = total;
    out.fuzzy = fuzzy != 0;
    if (f.size() > 1) out.error = unescapeField(f[1]);
    out.rows.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        if (!readLine(line)) {
            err = "index service went away";
            return false;
        }
        std::vector<std::string> r = splitTabs(line);
        if (r.size() < 5) continue;
        Row row;
        row.flags = uint8_t(std::atoi(r[0].c_str()));
        row.size = std::strtoull(r[1].c_str(), nullptr, 10);
        row.mtime = uint32_t(std::strtoul(r[2].c_str(), nullptr, 10));
        row.score = std::atoi(r[3].c_str());
        row.path = unescapeField(r[4]);
        out.rows.push_back(std::move(row));
    }
    return true;
}

bool IndexClient::content(const std::string& query, const std::string& scope, const std::atomic<bool>& cancel,
                          const std::function<void(ContentHit&&)>& onHit, uint64_t& scanned, std::string& err) {
    if (!sendLine("CONTENT\t" + escapeField(scope) + "\t" + escapeField(query))) {
        err = "index service went away";
        return false;
    }
    std::string line;
    while (!cancel) {
        pollfd p{fd_, POLLIN, 0};
        if (buf_.find('\n') == std::string::npos && poll(&p, 1, 100) == 0) continue;
        if (!readLine(line)) {
            err = "index service went away";
            return false;
        }
        if (line.rfind("DONE", 0) == 0) {
            scanned = std::strtoull(line.c_str() + 5, nullptr, 10);
            return true;
        }
        std::vector<std::string> r = splitTabs(line);
        if (r.size() < 4 || r[0] != "C") continue;
        ContentHit h;
        h.line = std::atoi(r[1].c_str());
        h.path = unescapeField(r[2]);
        h.snippet = unescapeField(r[3]);
        onHit(std::move(h));
    }
    close();  // the daemon sees the closed socket and stops reading files
    return true;
}

bool IndexClient::status(EngineStatus& s, std::string& err) {
    std::string line;
    if (!sendLine("STATUS") || !readLine(line) || line.rfind("STATUS ", 0) != 0) {
        err = "index service went away";
        return false;
    }
    std::vector<std::string> f = splitTabs(line);
    unsigned long long e = 0, fi = 0, fo = 0, m = 0, sc = 0;
    int scanning = 0;
    std::sscanf(f[0].c_str(),
                "STATUS entries=%llu files=%llu folders=%llu memory=%llu scanning=%d scanned=%llu last_sweep=%u "
                "snapshot=%u watches=%d",
                &e, &fi, &fo, &m, &scanning, &sc, &s.lastSweep, &s.snapshotTime, &s.watches);
    s.entries = e;
    s.files = fi;
    s.folders = fo;
    s.memoryBytes = m;
    s.scanning = scanning != 0;
    s.scanned = sc;
    s.roots.clear();
    if (f.size() > 1) {
        std::string cur;
        for (char c : f[1] + ";") {
            if (c == ';') {
                if (!cur.empty()) s.roots.push_back(unescapeField(cur));
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
    }
    return true;
}

bool IndexClient::touch(const std::string& folder) {
    std::string line;
    return sendLine("TOUCH\t" + escapeField(folder)) && readLine(line);
}

bool IndexClient::rebuild() {
    std::string line;
    return sendLine("REBUILD") && readLine(line);
}

bool IndexClient::quit() {
    std::string line;
    return sendLine("QUIT") && readLine(line);
}

}  // namespace burrow
