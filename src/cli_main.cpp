// Headless build (BURROW_GUI=OFF): the CLI and the index daemon only.
#include <cstdio>

#include "cli.h"

int main(int argc, char** argv) {
    int rc = burrow::runCli(argc, argv);
    if (rc >= 0) return rc;
    std::fprintf(stderr, "burrow: built without the window; try `burrow search <words>` or `burrow --help`\n");
    return 2;
}
