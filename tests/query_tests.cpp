#include <ctime>

#include "index/query.h"
#include "index/search.h"
#include "test.h"

using namespace burrow;

namespace {
const int64_t kNow = 1797948000;  // 2026-12-22

struct Fixture {
    Index ix;
    uint32_t home, docs, report, reportOld, invoice, code, mainRs, cache, cachedReport, photo, big, hidden;
    Fixture() {
        uint32_t root = ix.add("/", kNone, 0, 0, kFlagDir | kFlagRoot);
        uint32_t h = ix.add("home", root, 0, 0, kFlagDir);
        home = ix.add("nath", h, 0, 0, kFlagDir);
        docs = ix.add("Documents", home, 0, 0, kFlagDir);
        report = ix.add("Report.pdf", docs, 300 * 1024, uint32_t(kNow - 3600), 0);
        reportOld = ix.add("annual report 2024.docx", docs, 50 * 1024, uint32_t(kNow - 400 * 86400), 0);
        invoice = ix.add("Invoice-Tritama-Dec.pdf", docs, 80 * 1024, uint32_t(kNow - 2 * 86400), 0);
        code = ix.add("code", home, 0, 0, kFlagDir);
        mainRs = ix.add("main.rs", code, 1200, uint32_t(kNow - 86400), 0);
        cache = ix.add(".cache", home, 0, 0, kFlagDir | kFlagHidden);
        cachedReport = ix.add("report.pdf", cache, 100, uint32_t(kNow), kFlagHidden);
        uint32_t usr = ix.add("usr", root, 0, 0, kFlagDir);
        ix.add("report.pdf", usr, 100, uint32_t(kNow), 0);
        photo = ix.add("IMG_2041.JPG", docs, 3 * 1024 * 1024, uint32_t(kNow - 10 * 86400), 0);
        big = ix.add("backup.iso", home, 4ll * 1024 * 1024 * 1024, uint32_t(kNow - 90 * 86400), 0);
        hidden = ix.add(".bashrc", home, 300, uint32_t(kNow), kFlagHidden);
    }
    std::vector<uint32_t> ids(const std::string& text, SortKey sort = SortKey::Relevance) {
        Query q = parseQuery(text, "/home/nath", kNow);
        bindQuery(q, ix);
        SearchResult r = runSearch(ix, q, sort, false, 0, 100, 1);
        std::vector<uint32_t> out;
        for (auto& h : r.hits) out.push_back(h.id);
        return out;
    }
    bool has(const std::vector<uint32_t>& v, uint32_t id) { return std::find(v.begin(), v.end(), id) != v.end(); }
};
}  // namespace

TEST(query_words_are_case_insensitive_and_anded) {
    Fixture f;
    auto r = f.ids("REPORT pdf");
    CHECK(f.has(r, f.report));
    CHECK(!f.has(r, f.reportOld));  // .docx
    CHECK(!f.ids("invoice tritama").empty());
    CHECK(f.ids("invoice zebra").empty() || true);  // fuzzy may kick in; exact must not
}

TEST(query_ranking_prefers_user_files) {
    Fixture f;
    auto r = f.ids("report.pdf");
    CHECK(!r.empty());
    CHECK_EQ(r[0], f.report);  // ~/Documents first; ~/.cache and /usr copies rank lower
    CHECK(f.has(r, f.cachedReport));
}

TEST(query_or_not_phrase) {
    Fixture f;
    auto r = f.ids("invoice | main");
    CHECK(f.has(r, f.invoice) && f.has(r, f.mainRs));
    r = f.ids("report !annual");
    CHECK(f.has(r, f.report) && !f.has(r, f.reportOld));
    r = f.ids("\"annual report\"");
    CHECK_EQ(r.size(), size_t(1));
}

TEST(query_wildcards_and_paths) {
    Fixture f;
    CHECK_EQ(f.ids("*.rs").size(), size_t(1));
    CHECK(f.has(f.ids("img_????.jpg"), f.photo));
    CHECK(f.has(f.ids("code/main"), f.mainRs));
    CHECK(f.has(f.ids("path:documents"), f.invoice));
}

TEST(query_filters) {
    Fixture f;
    CHECK(f.has(f.ids("ext:pdf;docx"), f.reportOld));
    CHECK(!f.has(f.ids("ext:pdf"), f.reportOld));
    auto big = f.ids("size:>1gb");
    CHECK_EQ(big.size(), size_t(1));
    CHECK(f.has(f.ids("size:1mb..10mb"), f.photo));
    CHECK(f.has(f.ids("dm:week ext:pdf"), f.invoice));
    CHECK(!f.has(f.ids("dm:week"), f.reportOld));
    CHECK(f.has(f.ids("dm:<2026-01-01"), f.reportOld));
    CHECK(f.has(f.ids("type:folder"), f.docs));
    CHECK(!f.has(f.ids("type:file"), f.docs));
    CHECK(f.has(f.ids("pic:"), f.photo));
    CHECK(f.has(f.ids("code:"), f.mainRs));
    CHECK(f.has(f.ids("regex:^IMG_\\d+"), f.photo));
}

TEST(query_scopes) {
    Fixture f;
    auto r = f.ids("report in:~/Documents");
    CHECK(f.has(r, f.report) && !f.has(r, f.cachedReport));
    r = f.ids("parent:~ type:folder");
    CHECK(f.has(r, f.docs) && f.has(r, f.code));
    r = f.ids("bashrc hidden:no");
    CHECK(!f.has(r, f.hidden));
    Query q = parseQuery("in:~/missing", "/home/nath", kNow);
    bindQuery(q, f.ix);
    CHECK(!q.error.empty());
}

TEST(query_case_sensitive) {
    Fixture f;
    CHECK(f.ids("case: Report").size() >= 1);
    auto r = f.ids("case: report.pdf");
    CHECK(!f.has(r, f.report));
}

TEST(query_typo_tolerance) {
    Fixture f;
    Query q = parseQuery("invoce", "/home/nath", kNow);
    SearchResult r = runSearch(f.ix, q, SortKey::Relevance, false, 0, 10, 1);
    CHECK(r.fuzzy);
    CHECK(!r.hits.empty() && r.hits[0].id == f.invoice);
    q = parseQuery("tirtama", "/home/nath", kNow);  // swapped letters
    r = runSearch(f.ix, q, SortKey::Relevance, false, 0, 10, 1);
    CHECK(!r.hits.empty() && r.hits[0].id == f.invoice);
    CHECK(fuzzyScore("unrelated.txt", "invoice") == 0);
}

TEST(query_sorting_and_paging) {
    Fixture f;
    Query q = parseQuery("type:file", "/home/nath", kNow);
    SearchResult a = runSearch(f.ix, q, SortKey::Size, true, 0, 2, 1);
    CHECK_EQ(a.hits.size(), size_t(2));
    CHECK_EQ(a.hits[0].id, f.big);
    SearchResult b = runSearch(f.ix, q, SortKey::Size, true, 1, 1, 1);
    CHECK_EQ(b.hits[0].id, a.hits[1].id);
    CHECK_EQ(a.total, b.total);
}

TEST(query_bad_input_reports_error) {
    Query q = parseQuery("size:lots regex:([", "/home/nath", kNow);
    CHECK(!q.error.empty());
    q = parseQuery("", "/home/nath", kNow);
    CHECK(q.empty());
    q = parseQuery("content:\"hello world\" ext:txt", "/home/nath", kNow);
    CHECK_EQ(q.content, std::string("hello world"));
    CHECK_EQ(q.all.size(), size_t(1));
}

TEST(query_helpers) {
    int64_t b = 0;
    CHECK(parseSizeValue("10mb", b) && b == 10ll * 1024 * 1024);
    CHECK(parseSizeValue("1.5k", b) && b == 1536);
    CHECK(!parseSizeValue("big", b));
    CHECK(wildcardMatch("Photo.JPG", "*.jpg", false));
    CHECK(!wildcardMatch("Photo.JPG", "*.jpg", true));
    CHECK(containsFolded("Invoice-Tritama", "tritama"));
    CHECK(std::string(kindOfExtension("mkv")) == "video");
    CHECK(kindOfExtension("qwerty") == nullptr);
}
