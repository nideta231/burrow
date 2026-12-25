#pragma once

#ifndef BURROW_VERSION
#define BURROW_VERSION "0.1.2"
#endif

namespace burrow {
// Handles `burrow <command>`; returns -1 when argv is not a CLI command (open the window).
int runCli(int argc, char** argv);
}  // namespace burrow
