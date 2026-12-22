// Minimal test harness: TEST(name) { CHECK(expr); CHECK_EQ(a, b); }
#pragma once

#include <cstdio>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace t {
struct Case {
    const char* name;
    std::function<void()> fn;
};
std::vector<Case>& cases();
extern int failures;
struct Reg {
    Reg(const char* n, std::function<void()> f) { cases().push_back({n, std::move(f)}); }
};
std::string tempDir(const char* tag);
void writeFile(const std::string& path, const std::string& data);
}  // namespace t

#define TEST(name)                               \
    static void name();                          \
    static t::Reg reg_##name(#name, name);       \
    static void name()

#define CHECK(x)                                                                  \
    do {                                                                          \
        if (!(x)) {                                                               \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);            \
            ++t::failures;                                                        \
        }                                                                         \
    } while (0)

#define CHECK_EQ(a, b)                                                                       \
    do {                                                                                     \
        auto va = (a);                                                                       \
        auto vb = (b);                                                                       \
        if (!(va == vb)) {                                                                   \
            std::ostringstream os;                                                           \
            os << va << " != " << vb;                                                        \
            std::printf("  FAIL %s:%d: %s == %s (%s)\n", __FILE__, __LINE__, #a, #b, os.str().c_str()); \
            ++t::failures;                                                                   \
        }                                                                                    \
    } while (0)
