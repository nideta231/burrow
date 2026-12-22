// `burrow daemon`: one index for the whole session, shared over a Unix socket
// ($XDG_RUNTIME_DIR/burrow/index.sock, folder mode 0700) by the window, the CLI and KRunner.
//
// Protocol (one request per line, tab-separated, newlines/tabs in paths escaped as \n \t \\):
//   SEARCH <sort> <desc> <offset> <limit>\t<scope>\t<query>
//     -> OK <total> <count> <ms> <fuzzy>\t<error>   then <count> rows: <flags>\t<size>\t<mtime>\t<score>\t<path>
//   CONTENT\t<scope>\t<query>   -> rows "C\t<line>\t<path>\t<snippet>" ... then "DONE <scanned>"
//                                  (closing the connection cancels it)
//   STATUS                     -> "STATUS <key>=<value> ..." one line
//   TOUCH\t<folder>            -> OK      (rescan that folder now)
//   REBUILD                    -> OK
//   QUIT                       -> OK, then the daemon exits
#pragma once

#include <atomic>
#include <functional>
#include <string>

#include "index/engine.h"

namespace burrow {

std::string socketPath();
std::string escapeField(const std::string& s);
std::string unescapeField(const std::string& s);

// Serves until QUIT or SIGTERM. Returns the process exit code.
int runDaemon(bool foreground);

class IndexClient {
public:
    ~IndexClient();
    // Connects, starting `burrow daemon` in the background first if nobody answers.
    bool connect(bool spawnIfMissing, std::string& err);
    bool connected() const { return fd_ >= 0; }
    void close();

    bool search(const std::string& query, SortKey sort, bool desc, size_t offset, size_t limit,
                const std::string& scope, Page& out, std::string& err);
    bool content(const std::string& query, const std::string& scope, const std::atomic<bool>& cancel,
                 const std::function<void(ContentHit&&)>& onHit, uint64_t& scanned, std::string& err);
    bool status(EngineStatus& out, std::string& err);
    bool touch(const std::string& folder);
    bool rebuild();
    bool quit();

private:
    bool sendLine(const std::string& line);
    bool readLine(std::string& line);
    int fd_ = -1;
    std::string buf_;
};

std::string sortName(SortKey k);
SortKey sortFromName(const std::string& s);

}  // namespace burrow
