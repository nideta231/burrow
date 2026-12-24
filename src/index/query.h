// Search syntax (Everything-style), parsed once per keystroke and matched per entry.
//
//   report pdf            both words appear in the name (any order, any case)
//   report | invoice      either word
//   !draft                name must not contain "draft"
//   "annual report"       exact phrase, spaces included
//   *.rs   rep?rt         wildcards match the WHOLE name
//   src/ui                a term with "/" matches the full path
//   ext:pdf;docx          extension list
//   size:>10mb  size:1mb..50mb  size:<4k  size:0
//   dm:today  dm:yesterday  dm:week  dm:month  dm:year  dm:>2026-01-01  dm:2026-01..2026-03
//   type:file  type:folder
//   pic: video: audio: doc: zip: code:     file kinds by extension
//   in:~/Workspace        only below that folder        parent:~/Downloads   direct children only
//   path:invoices         substring of the full path    regex:^IMG_\d+\.jpg$
//   case:                 case-sensitive                hidden:no   hide dot-files
//   content:"text"        files whose CONTENT has the text (read on demand)
#pragma once

#include <cstdint>
#include <memory>
#include <regex>
#include <string>
#include <vector>

#include "index/index.h"

namespace burrow {

enum class TermKind { Text, Wildcard, PathText, Regex, Ext, Size, Date, Type, Kind, In, Parent, Hidden };

struct Term {
    TermKind kind = TermKind::Text;
    bool negate = false;
    std::string text;                 // folded when not case-sensitive
    std::vector<std::string> list;    // ext: values (folded, no dots)
    int64_t lo = INT64_MIN, hi = INT64_MAX;  // size bytes / date seconds (inclusive)
    bool wantDir = false;             // type:
    uint32_t dirId = kNone;           // in: / parent: (resolved against the index)
    std::shared_ptr<std::regex> re;
};

struct Query {
    std::vector<std::vector<Term>> all;  // AND of OR-groups
    bool caseSensitive = false;
    bool hideHidden = false;
    std::string content;   // content:"..." (empty = none)
    std::string error;     // shown under the search box; the query still runs without the bad term
    bool empty() const { return all.empty() && content.empty(); }
    bool needsPath() const;
    std::vector<std::string> plainWords() const;  // for highlighting and fuzzy fallback
};

// `home` expands "~"; `now` anchors dm:today etc. Folder filters are resolved in bindQuery().
Query parseQuery(const std::string& text, const std::string& home, int64_t now);
// Resolves in:/parent: folders to index ids (call under the index read lock).
void bindQuery(Query& q, const Index& ix);

// Size/date helpers (also used by the UI for the filter chips).
bool parseSizeValue(const std::string& s, int64_t& bytes);
bool parseDateRange(const std::string& s, int64_t now, int64_t& lo, int64_t& hi);
const char* kindOfExtension(const std::string& extLower);  // "pic", "video", ... or nullptr

// ASCII case folding of one byte (the fast path for ASCII search words).
inline char foldc(char c) { return (c >= 'A' && c <= 'Z') ? char(c + 32) : c; }
// Lower-cases ASCII plus the Latin-1, Latin Extended-A, Greek and Cyrillic capitals in UTF-8
// ("ÄRGER" -> "ärger", "ПРИВЕТ" -> "привет"). Each folded letter keeps its byte length.
std::string fold(std::string_view s);
void foldInto(std::string_view s, std::string& out);
inline bool hasNonAscii(std::string_view s) {
    for (char c : s)
        if ((unsigned char)c >= 0x80) return true;
    return false;
}
bool containsFolded(std::string_view hay, const std::string& needleFolded);
bool containsExact(std::string_view hay, const std::string& needle);
bool wildcardMatch(std::string_view name, const std::string& pattern, bool caseSensitive);

struct MatchContext {
    std::string path;  // filled lazily when a term needs it
    bool havePath = false;
};

// True when entry `id` satisfies the name/metadata part of the query (not content:).
bool matchEntry(const Index& ix, uint32_t id, const Query& q, MatchContext& ctx);

}  // namespace burrow
