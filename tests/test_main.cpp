#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <fstream>

#include "test.h"

namespace t {
std::vector<Case>& cases() {
    static std::vector<Case> c;
    return c;
}
int failures = 0;

std::string tempDir(const char* tag) {
    const char* base = std::getenv("TMPDIR");
    std::string tmpl = std::string(base && *base ? base : "/tmp") + "/burrow-test-" + tag + "-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back(0);
    char* d = mkdtemp(buf.data());
    return d ? d : "";
}

void writeFile(const std::string& path, const std::string& data) {
    std::string dir = path.substr(0, path.rfind('/'));
    std::string cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur.push_back(dir[i]);
        if (dir[i] == '/' || i + 1 == dir.size()) mkdir(cur.c_str(), 0755);
    }
    std::ofstream(path, std::ios::binary) << data;
}
}  // namespace t

int main(int argc, char** argv) {
    const char* only = argc > 1 ? argv[1] : nullptr;
    int run = 0;
    for (auto& c : t::cases()) {
        if (only && !std::strstr(c.name, only)) continue;
        int before = t::failures;
        c.fn();
        ++run;
        std::printf("%s %s\n", t::failures == before ? "ok  " : "FAIL", c.name);
    }
    std::printf("\n%d tests, %d failed checks\n", run, t::failures);
    return t::failures == 0 ? 0 : 1;
}
