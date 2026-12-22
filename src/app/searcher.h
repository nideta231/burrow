// Talks to the index service on a background thread so typing never waits on a search.
// The newest query always wins; stale answers are dropped by generation number.
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "index/engine.h"
#include "index/service.h"

namespace app {

struct SearchRequest {
    uint64_t gen = 0;
    std::string query;  // full query text (filters already appended)
    std::string scope;  // folder or empty = everywhere
    burrow::SortKey sort = burrow::SortKey::Relevance;
    bool desc = false;
    size_t limit = 400;
    bool content = false;  // query has content:"..."
};

struct SearchAnswer {
    uint64_t gen = 0;
    burrow::Page page;
    std::vector<burrow::ContentHit> contentHits;
    uint64_t contentScanned = 0;
    bool contentDone = false;
    bool ok = false;
    std::string error;
    double at = 0;
};

class Searcher {
public:
    ~Searcher();
    void start(std::function<void()> wake);
    void stop();
    uint64_t submit(SearchRequest r);  // returns its generation
    void cancel();                     // stop any running content search
    // Latest answer (copy); changed=true when it is new since the last call.
    bool poll(SearchAnswer& out);
    burrow::EngineStatus status();     // refreshed every few seconds
    bool serviceUp() const { return up_; }
    std::string serviceError();
    void touch(const std::string& folder);  // tell the index a folder changed
    void rebuild();

private:
    void loop();
    std::thread th_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool stop_ = false;
    bool hasReq_ = false;
    SearchRequest req_;
    SearchAnswer ans_;
    bool fresh_ = false;
    std::atomic<uint64_t> gen_{0};
    std::atomic<bool> cancel_{false};
    std::vector<std::string> touches_;
    bool rebuild_ = false;
    burrow::EngineStatus status_;
    double statusAt_ = 0;
    std::atomic<bool> up_{false};
    std::string err_;
    std::function<void()> wake_;
};

}  // namespace app
