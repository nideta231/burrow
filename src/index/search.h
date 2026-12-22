// Runs a parsed query over the whole index on every core, ranks and pages the hits.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "index/index.h"
#include "index/query.h"

namespace burrow {

enum class SortKey { Relevance, Name, Path, Size, Modified, Kind };

struct Hit {
    uint32_t id;
    int32_t score;
};

struct SearchResult {
    std::vector<Hit> hits;  // the requested page only
    uint64_t total = 0;     // every match
    double ms = 0;
    bool fuzzy = false;     // no exact match: these are typo-tolerant matches
};

// Caller holds the index read lock for the duration (results reference entry ids).
SearchResult runSearch(const Index& ix, const Query& q, SortKey sort, bool descending, size_t offset,
                       size_t limit, int threads = 0);

// All matches (unranked), e.g. the candidate files for a content search. Capped at `cap`.
std::vector<uint32_t> allMatches(const Index& ix, const Query& q, size_t cap, int threads = 0);

// Rank of one match: exact name > prefix > word start > anywhere, user files before system ones,
// recent before old, shallow before deep.
int32_t scoreEntry(const Index& ix, uint32_t id, const std::vector<std::string>& words, uint32_t now);

// Typo-tolerant test used when nothing matches exactly: every letter of the word appears in order
// (one letter may be wrong or swapped). Returns a score > 0 on a match.
int32_t fuzzyScore(std::string_view name, const std::string& wordFolded);

// ---- content search (content:"...") ----
struct ContentHit {
    std::string path;
    int line = 0;
    std::string snippet;
};

// Reads each candidate file (skips binaries, anything over 64 MB and known media/archive types)
// on several threads and calls onHit for the first match per file. Stops early on cancel.
void contentSearch(const std::vector<std::string>& paths, const std::string& needle, bool caseSensitive,
                   const std::atomic<bool>& cancel, const std::function<void(ContentHit&&)>& onHit,
                   std::atomic<uint64_t>* scanned = nullptr, int threads = 0);

}  // namespace burrow
