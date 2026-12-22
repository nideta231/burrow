#include "app/searcher.h"

#include <chrono>

namespace app {

namespace {
double monoSec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

Searcher::~Searcher() { stop(); }

void Searcher::start(std::function<void()> wake) {
    wake_ = std::move(wake);
    th_ = std::thread([this] { loop(); });
}

void Searcher::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cancel_ = true;
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

uint64_t Searcher::submit(SearchRequest r) {
    r.gen = ++gen_;
    cancel_ = true;  // a running content search for an older query stops
    {
        std::lock_guard<std::mutex> lk(mu_);
        req_ = std::move(r);
        hasReq_ = true;
    }
    cv_.notify_all();
    return gen_;
}

void Searcher::cancel() {
    cancel_ = true;
    ++gen_;
}

bool Searcher::poll(SearchAnswer& out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!fresh_) return false;
    out = ans_;
    fresh_ = false;
    return true;
}

burrow::EngineStatus Searcher::status() {
    std::lock_guard<std::mutex> lk(mu_);
    return status_;
}

std::string Searcher::serviceError() {
    std::lock_guard<std::mutex> lk(mu_);
    return err_;
}

void Searcher::touch(const std::string& folder) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        touches_.push_back(folder);
    }
    cv_.notify_all();
}

void Searcher::rebuild() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        rebuild_ = true;
    }
    cv_.notify_all();
}

void Searcher::loop() {
    burrow::IndexClient client;
    double lastTry = 0;
    for (;;) {
        SearchRequest r;
        bool have = false;
        std::vector<std::string> touches;
        bool rebuild = false;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait_for(lk, std::chrono::milliseconds(1500),
                         [&] { return stop_ || hasReq_ || !touches_.empty() || rebuild_; });
            if (stop_) return;
            if (hasReq_) {
                r = req_;
                hasReq_ = false;
                have = true;
            }
            touches.swap(touches_);
            rebuild = rebuild_;
            rebuild_ = false;
        }
        if (!client.connected() && monoSec() - lastTry > 2.0) {
            lastTry = monoSec();
            std::string e;
            bool ok = client.connect(true, e);
            up_ = ok;
            std::lock_guard<std::mutex> lk(mu_);
            err_ = ok ? "" : e;
        }
        if (!client.connected()) {
            if (have) {
                std::lock_guard<std::mutex> lk(mu_);
                ans_ = SearchAnswer();
                ans_.gen = r.gen;
                ans_.error = err_.empty() ? "The search index is not running" : err_;
                fresh_ = true;
            }
            if (wake_) wake_();
            continue;
        }
        for (auto& t : touches) client.touch(t);
        if (rebuild) client.rebuild();
        if (have && r.gen == gen_) {
            SearchAnswer a;
            a.gen = r.gen;
            std::string e;
            a.ok = client.search(r.query, r.sort, r.desc, 0, r.limit, r.scope, a.page, e);
            a.error = e;
            a.at = monoSec();
            {
                std::lock_guard<std::mutex> lk(mu_);
                ans_ = a;
                fresh_ = true;
            }
            if (wake_) wake_();
            if (a.ok && r.content && r.gen == gen_) {
                // Content search streams its hits on a second connection, so it can be cancelled.
                burrow::IndexClient cc;
                if (cc.connect(false, e)) {
                    cancel_ = false;
                    uint64_t scanned = 0;
                    double lastPush = 0;
                    cc.content(r.query, r.scope, cancel_,
                               [&](burrow::ContentHit&& h) {
                                   std::lock_guard<std::mutex> lk(mu_);
                                   if (ans_.gen != r.gen) return;
                                   ans_.contentHits.push_back(std::move(h));
                                   if (monoSec() - lastPush > 0.08) {
                                       fresh_ = true;
                                       lastPush = monoSec();
                                       if (wake_) wake_();
                                   }
                               },
                               scanned, e);
                    std::lock_guard<std::mutex> lk(mu_);
                    if (ans_.gen == r.gen) {
                        ans_.contentDone = true;
                        ans_.contentScanned = scanned;
                        fresh_ = true;
                    }
                }
                if (wake_) wake_();
            }
        }
        if (monoSec() - statusAt_ > 2.5) {
            burrow::EngineStatus s;
            std::string e;
            if (client.status(s, e)) {
                std::lock_guard<std::mutex> lk(mu_);
                bool changed = s.entries != status_.entries || s.scanning != status_.scanning;
                status_ = s;
                statusAt_ = monoSec();
                if (changed && wake_) wake_();
            }
            up_ = client.connected();
        }
    }
}

}  // namespace app
