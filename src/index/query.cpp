#include "index/query.h"

#include <cctype>
#include <cstring>
#include <ctime>

namespace burrow {

namespace {
// Lower case for the scripts whose capitals map by a fixed offset; anything else is unchanged.
uint32_t lowerCp(uint32_t c) {
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 0x20;               // À..Þ
    if (c >= 0x100 && c <= 0x137) return c | 1;                             // Ā..ķ (pairs)
    if (c >= 0x139 && c <= 0x148) return (c & 1) ? c + 1 : c;               // Ĺ..ň
    if (c >= 0x14A && c <= 0x177) return c | 1;                             // Ŋ..ŷ
    if (c == 0x178) return 0xFF;                                            // Ÿ
    if (c == 0x179 || c == 0x17B || c == 0x17D) return c + 1;               // Ź Ż Ž
    if (c >= 0x391 && c <= 0x3AB && c != 0x3A2) return c + 0x20;            // Α..Ϋ
    if (c == 0x3C2) return 0x3C3;                                           // final ς = σ
    if (c == 0x386) return 0x3AC;
    if (c >= 0x388 && c <= 0x38A) return c + 0x25;
    if (c == 0x38C) return 0x3CC;
    if (c == 0x38E || c == 0x38F) return c + 0x3F;
    if (c >= 0x400 && c <= 0x40F) return c + 0x50;                          // Ѐ..Џ
    if (c >= 0x410 && c <= 0x42F) return c + 0x20;                          // А..Я
    if (c >= 0x460 && c <= 0x481) return c | 1;                             // Ѡ..ҁ (pairs)
    if (c >= 0x48A && c <= 0x4BF) return c | 1;                             // Ҋ..ҿ (pairs)
    return c;
}
}  // namespace

void foldInto(std::string_view s, std::string& o) {
    o.resize(s.size());
    size_t i = 0;
    for (; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            o[i] = foldc(char(c));
            continue;
        }
        // Two-byte sequences cover every letter lowerCp() changes (U+0080..U+07FF).
        if (c >= 0xC2 && c <= 0xDF && i + 1 < s.size() && ((unsigned char)s[i + 1] & 0xC0) == 0x80) {
            uint32_t cp = ((c & 0x1Fu) << 6) | ((unsigned char)s[i + 1] & 0x3Fu);
            uint32_t lc = lowerCp(cp);
            o[i] = char(0xC0 | (lc >> 6));
            o[i + 1] = char(0x80 | (lc & 0x3F));
            ++i;
            continue;
        }
        o[i] = char(c);
    }
}

std::string fold(std::string_view s) {
    std::string o;
    foldInto(s, o);
    return o;
}

bool containsFolded(std::string_view h, const std::string& n) {
    size_t m = n.size();
    if (m == 0) return true;
    if (h.size() < m) return false;
    if (hasNonAscii(n)) {
        // A non-ASCII word ("ärger"): fold the name the same way, then compare bytes.
        thread_local std::string buf;
        foldInto(h, buf);
        return buf.find(n) != std::string::npos;
    }
    const char f = n[0];
    const char fu = (f >= 'a' && f <= 'z') ? char(f - 32) : f;
    const char* p = h.data();
    const size_t last = h.size() - m;
    for (size_t i = 0; i <= last; ++i) {
        if (p[i] != f && p[i] != fu) continue;
        size_t k = 1;
        while (k < m && foldc(p[i + k]) == n[k]) ++k;
        if (k == m) return true;
    }
    return false;
}

bool containsExact(std::string_view h, const std::string& n) { return h.find(n) != std::string_view::npos; }

bool wildcardMatch(std::string_view s, const std::string& p, bool cs) {
    if (!cs && hasNonAscii(p)) return wildcardMatch(fold(s), fold(p), true);
    size_t si = 0, pi = 0, star = std::string::npos, mark = 0;
    auto eq = [&](char a, char b) { return cs ? a == b : foldc(a) == foldc(b); };
    while (si < s.size()) {
        if (pi < p.size() && (p[pi] == '?' || (p[pi] != '*' && eq(p[pi], s[si])))) {
            ++si;
            ++pi;
        } else if (pi < p.size() && p[pi] == '*') {
            star = pi++;
            mark = si;
        } else if (star != std::string::npos) {
            pi = star + 1;
            si = ++mark;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

const char* kindOfExtension(const std::string& e) {
    struct K {
        const char* kind;
        const char* exts;
    };
    static const K kinds[] = {
        {"pic", " jpg jpeg png gif bmp webp svg tif tiff heic heif avif ico raw cr2 nef arw dng psd xcf kra jxl "},
        {"video", " mp4 mkv webm avi mov wmv flv m4v mpg mpeg 3gp ts m2ts ogv "},
        {"audio", " mp3 flac wav ogg opus m4a aac wma aiff alac mid midi ape "},
        {"doc", " pdf doc docx odt rtf txt md xls xlsx ods csv ppt pptx odp epub tex pages key numbers "},
        {"zip", " zip rar 7z tar gz tgz bz2 xz zst lz4 iso deb rpm apk jar cab appimage "},
        {"code", " c h cpp hpp cc cxx cs java kt kts py js mjs ts tsx jsx rs go rb php swift lua sh fish zsh bash "
                 "sql html css scss json yaml yml toml xml gradle cmake mk dart vue svelte zig ini conf "},
    };
    if (e.empty() || e.size() > 12) return nullptr;
    std::string key = " " + e + " ";
    for (const K& k : kinds)
        if (std::strstr(k.exts, key.c_str())) return k.kind;
    return nullptr;
}

bool parseSizeValue(const std::string& s0, int64_t& bytes) {
    std::string s = fold(s0);
    if (s.empty()) return false;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) return false;
    std::string unit(end);
    double mul = 1;
    if (unit.empty() || unit == "b") mul = 1;
    else if (unit == "k" || unit == "kb") mul = 1024.0;
    else if (unit == "m" || unit == "mb") mul = 1024.0 * 1024;
    else if (unit == "g" || unit == "gb") mul = 1024.0 * 1024 * 1024;
    else if (unit == "t" || unit == "tb") mul = 1024.0 * 1024 * 1024 * 1024;
    else return false;
    bytes = int64_t(v * mul);
    return true;
}

namespace {

int64_t startOfDay(int64_t t) {
    time_t tt = time_t(t);
    struct tm lt;
    localtime_r(&tt, &lt);
    lt.tm_hour = lt.tm_min = lt.tm_sec = 0;
    return int64_t(mktime(&lt));
}

// "2026", "2026-03", "2026-03-14" -> [start, end] in local time.
bool parseDay(const std::string& s, int64_t& lo, int64_t& hi) {
    int y = 0, m = 0, d = 0;
    int n = std::sscanf(s.c_str(), "%d-%d-%d", &y, &m, &d);
    if (n < 1 || y < 1970 || y > 2105) return false;
    struct tm a = {};
    a.tm_year = y - 1900;
    a.tm_mon = n >= 2 ? m - 1 : 0;
    a.tm_mday = n >= 3 ? d : 1;
    a.tm_isdst = -1;
    struct tm b = a;
    if (n == 1) b.tm_year += 1;
    else if (n == 2) b.tm_mon += 1;
    else b.tm_mday += 1;
    lo = int64_t(mktime(&a));
    hi = int64_t(mktime(&b)) - 1;
    return lo >= 0;
}

}  // namespace

bool parseDateRange(const std::string& s0, int64_t now, int64_t& lo, int64_t& hi) {
    std::string s = fold(s0);
    int64_t today = startOfDay(now);
    lo = INT64_MIN;
    hi = INT64_MAX;
    if (s == "today") { lo = today; return true; }
    if (s == "yesterday") { lo = startOfDay(today - 3600); hi = today - 1; return true; }
    if (s == "week" || s == "thisweek") { lo = today - 6 * 86400; return true; }
    if (s == "month" || s == "thismonth") { lo = today - 29 * 86400; return true; }
    if (s == "year" || s == "thisyear") { lo = today - 364 * 86400; return true; }
    int64_t a, b;
    if (s.size() > 1 && (s[0] == '>' || s[0] == '<')) {
        bool orEq = s.size() > 2 && s[1] == '=';
        if (!parseDay(s.substr(orEq ? 2 : 1), a, b)) return false;
        if (s[0] == '>') lo = orEq ? a : b + 1;
        else hi = orEq ? b : a - 1;
        return true;
    }
    size_t dots = s.find("..");
    if (dots != std::string::npos) {
        int64_t a2, b2;
        if (!parseDay(s.substr(0, dots), a, b) || !parseDay(s.substr(dots + 2), a2, b2)) return false;
        lo = a;
        hi = b2;
        return true;
    }
    if (!parseDay(s, a, b)) return false;
    lo = a;
    hi = b;
    return true;
}

namespace {

bool parseSizeRange(const std::string& s0, int64_t& lo, int64_t& hi) {
    std::string s = fold(s0);
    lo = INT64_MIN;
    hi = INT64_MAX;
    struct Named { const char* n; int64_t a, b; };
    static const Named named[] = {{"empty", 0, 0},
                                  {"tiny", 0, 10 * 1024},
                                  {"small", 10 * 1024 + 1, 100 * 1024},
                                  {"medium", 100 * 1024 + 1, 1024 * 1024},
                                  {"large", 1024 * 1024 + 1, 16ll * 1024 * 1024},
                                  {"huge", 16ll * 1024 * 1024 + 1, 128ll * 1024 * 1024},
                                  {"gigantic", 128ll * 1024 * 1024 + 1, INT64_MAX}};
    for (const Named& n : named)
        if (s == n.n) { lo = n.a; hi = n.b; return true; }
    int64_t v;
    if (s.size() > 1 && (s[0] == '>' || s[0] == '<')) {
        bool orEq = s.size() > 2 && s[1] == '=';
        if (!parseSizeValue(s.substr(orEq ? 2 : 1), v)) return false;
        if (s[0] == '>') lo = orEq ? v : v + 1;
        else hi = orEq ? v : v - 1;
        return true;
    }
    size_t dots = s.find("..");
    if (dots != std::string::npos) {
        int64_t v2;
        if (!parseSizeValue(s.substr(0, dots), v) || !parseSizeValue(s.substr(dots + 2), v2)) return false;
        lo = v;
        hi = v2;
        return true;
    }
    if (!parseSizeValue(s, v)) return false;
    lo = hi = v;
    return true;
}

std::vector<std::string> tokenize(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    bool quote = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '"') {
            quote = !quote;
            cur.push_back('"');
            continue;
        }
        if (!quote && (c == ' ' || c == '\t')) {
            if (!cur.empty()) out.push_back(std::move(cur));
            cur.clear();
            continue;
        }
        if (!quote && c == '|') {
            if (!cur.empty()) out.push_back(std::move(cur));
            cur.clear();
            out.push_back("|");
            continue;
        }
        cur.push_back(c);
    }
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}

std::string unquote(const std::string& s) {
    std::string o;
    for (char c : s)
        if (c != '"') o.push_back(c);
    return o;
}

std::string expandHome(const std::string& p, const std::string& home) {
    if (p == "~") return home;
    if (p.rfind("~/", 0) == 0) return home + p.substr(1);
    std::string o = p;
    while (o.size() > 1 && o.back() == '/') o.pop_back();
    return o;
}

}  // namespace

bool Query::needsPath() const {
    for (auto& g : all)
        for (auto& t : g)
            if (t.kind == TermKind::PathText) return true;
    return false;
}

std::vector<std::string> Query::plainWords() const {
    std::vector<std::string> w;
    for (auto& g : all)
        for (auto& t : g)
            if (t.kind == TermKind::Text && !t.negate) w.push_back(t.text);
    return w;
}

Query parseQuery(const std::string& text, const std::string& home, int64_t now) {
    Query q;
    std::vector<std::string> toks = tokenize(text);
    // First pass for global switches so every term is folded the same way.
    for (auto& t : toks) {
        std::string f = fold(t);
        if (f == "case:") q.caseSensitive = true;
        if (f == "hidden:no" || f == "nohidden:") q.hideHidden = true;
    }
    bool joinNext = false;
    for (size_t i = 0; i < toks.size(); ++i) {
        std::string tok = toks[i];
        if (tok == "|") {
            joinNext = !q.all.empty();
            continue;
        }
        Term t;
        if (tok.size() > 1 && tok[0] == '!') {
            t.negate = true;
            tok = tok.substr(1);
        }
        std::string lower = fold(tok);
        size_t colon = tok.find(':');
        std::string key = colon != std::string::npos && tok[0] != '"' ? lower.substr(0, colon) : std::string();
        std::string val = colon != std::string::npos ? unquote(tok.substr(colon + 1)) : std::string();
        bool known = true;
        if (key == "case" || (key == "hidden" && fold(val) == "no") || key == "nohidden") continue;
        if (key == "content") {
            if (!val.empty()) q.content = val;
            continue;
        } else if (key == "ext") {
            t.kind = TermKind::Ext;
            std::string cur;
            for (char c : fold(val) + ";") {
                if (c == ';' || c == ',') {
                    while (!cur.empty() && cur[0] == '.') cur.erase(0, 1);
                    if (!cur.empty()) t.list.push_back(cur);
                    cur.clear();
                } else {
                    cur.push_back(c);
                }
            }
            if (t.list.empty()) continue;
        } else if (key == "size") {
            t.kind = TermKind::Size;
            if (!parseSizeRange(val, t.lo, t.hi)) {
                q.error = "size: needs a value like >10mb, 1mb..5mb or large";
                continue;
            }
        } else if (key == "dm" || key == "date" || key == "modified") {
            t.kind = TermKind::Date;
            if (!parseDateRange(val, now, t.lo, t.hi)) {
                q.error = "dm: needs today, week, month, year or a date like >2026-01-01";
                continue;
            }
        } else if (key == "type") {
            t.kind = TermKind::Type;
            std::string v = fold(val);
            t.wantDir = v == "folder" || v == "dir" || v == "directory";
            if (!t.wantDir && v != "file") {
                q.error = "type: is file or folder";
                continue;
            }
        } else if (key == "folder" || key == "file") {
            t.kind = TermKind::Type;
            t.wantDir = key == "folder";
        } else if (key == "pic" || key == "image" || key == "video" || key == "audio" || key == "music" ||
                   key == "doc" || key == "zip" || key == "archive" || key == "code") {
            t.kind = TermKind::Kind;
            t.text = key == "image" ? "pic" : key == "music" ? "audio" : key == "archive" ? "zip" : key;
            if (!val.empty()) {  // "pic:holiday" = kind AND name contains holiday
                q.all.push_back({t});
                Term n;
                n.text = q.caseSensitive ? val : fold(val);
                q.all.push_back({n});
                joinNext = false;
                continue;
            }
        } else if (key == "in" || key == "parent") {
            t.kind = key == "in" ? TermKind::In : TermKind::Parent;
            t.text = expandHome(val, home);
            if (t.text.empty()) continue;
        } else if (key == "path") {
            t.kind = TermKind::PathText;
            t.text = q.caseSensitive ? val : fold(val);
        } else if (key == "regex") {
            t.kind = TermKind::Regex;
            try {
                auto flags = std::regex::ECMAScript | std::regex::optimize;
                if (!q.caseSensitive) flags |= std::regex::icase;
                t.re = std::make_shared<std::regex>(val, flags);
            } catch (const std::regex_error&) {
                q.error = "regex: pattern is not valid";
                continue;
            }
        } else {
            known = false;
        }
        if (!known) {
            std::string raw = unquote(tok);
            if (raw.empty()) continue;
            bool wild = raw.find_first_of("*?") != std::string::npos;
            if (raw.find('/') != std::string::npos) t.kind = TermKind::PathText;
            else if (wild) t.kind = TermKind::Wildcard;
            else t.kind = TermKind::Text;
            if (t.kind == TermKind::PathText) raw = expandHome(raw, home);
            t.text = (q.caseSensitive || t.kind == TermKind::Wildcard) ? raw : fold(raw);
        }
        if (joinNext && !q.all.empty()) q.all.back().push_back(std::move(t));
        else q.all.push_back({std::move(t)});
        joinNext = false;
    }
    return q;
}

void bindQuery(Query& q, const Index& ix) {
    for (auto& g : q.all)
        for (auto& t : g)
            if (t.kind == TermKind::In || t.kind == TermKind::Parent) {
                t.dirId = ix.lookupDir(t.text);
                if (t.dirId == kNone) q.error = "Folder not in the index: " + t.text;
            }
}

namespace {

std::string_view extensionOf(std::string_view name) {
    size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= name.size()) return {};
    return name.substr(dot + 1);
}

bool termMatch(const Index& ix, uint32_t id, const Term& t, const Query& q, MatchContext& ctx) {
    std::string_view nm = ix.name(id);
    bool dir = ix.flags[id] & kFlagDir;
    switch (t.kind) {
        case TermKind::Text:
            return q.caseSensitive ? containsExact(nm, t.text) : containsFolded(nm, t.text);
        case TermKind::Wildcard:
            return wildcardMatch(nm, t.text, q.caseSensitive);
        case TermKind::PathText:
            if (!ctx.havePath) {
                ctx.path.clear();
                ix.appendPath(id, ctx.path);
                ctx.havePath = true;
            }
            return q.caseSensitive ? containsExact(ctx.path, t.text) : containsFolded(ctx.path, t.text);
        case TermKind::Regex:
            return t.re && std::regex_search(nm.begin(), nm.end(), *t.re);
        case TermKind::Ext: {
            if (dir) return false;
            std::string_view e = extensionOf(nm);
            if (e.empty() || e.size() > 16) return false;
            char buf[17];
            for (size_t i = 0; i < e.size(); ++i) buf[i] = foldc(e[i]);
            std::string_view fe(buf, e.size());
            for (const std::string& x : t.list)
                if (fe == x) return true;
            return false;
        }
        case TermKind::Size:
            return !dir && int64_t(ix.sizeOf(id)) >= t.lo && int64_t(ix.sizeOf(id)) <= t.hi;
        case TermKind::Date:
            return int64_t(ix.mtime[id]) >= t.lo && int64_t(ix.mtime[id]) <= t.hi;
        case TermKind::Type:
            return dir == t.wantDir;
        case TermKind::Kind: {
            if (dir) return false;
            std::string_view e = extensionOf(nm);
            if (e.empty() || e.size() > 12) return false;
            std::string fe(e);
            for (char& c : fe) c = foldc(c);
            const char* k = kindOfExtension(fe);
            return k && t.text == k;
        }
        case TermKind::In:
            return t.dirId != kNone && id != t.dirId && ix.isUnder(id, t.dirId);
        case TermKind::Parent:
            return t.dirId != kNone && ix.parent[id] == t.dirId;
        case TermKind::Hidden:
            return true;
    }
    return false;
}

}  // namespace

bool matchEntry(const Index& ix, uint32_t id, const Query& q, MatchContext& ctx) {
    ctx.havePath = false;
    if (q.hideHidden && (ix.flags[id] & kFlagHidden)) return false;
    for (const auto& group : q.all) {
        bool any = false;
        for (const Term& t : group) {
            bool m = termMatch(ix, id, t, q, ctx);
            if (t.negate) m = !m;
            if (m) {
                any = true;
                break;
            }
        }
        if (!any) return false;
    }
    return true;
}

}  // namespace burrow
