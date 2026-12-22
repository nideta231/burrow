// Starting other programs: open a file with its app, a terminal in a folder, a command.
#pragma once

#include <string>
#include <vector>

#include "fs/mime.h"

namespace burrow::fs {

// Starts argv detached from Burrow (own session, stdio to /dev/null). Returns false + reason.
bool spawnDetached(const std::vector<std::string>& argv, const std::string& cwd, std::string& err);
// Runs argv and waits; captures stdout+stderr (up to 64 KB). Returns the exit code, -1 when it could not start.
int runCapture(const std::vector<std::string>& argv, std::string& output, const std::string& cwd = "");
bool haveProgram(const std::string& name);

// Opens with the default app; a program file (executable, AppImage) is never run from here.
bool openPath(const std::string& path, bool isDir, std::string& err);
bool openWith(const DesktopApp& app, const std::vector<std::string>& paths, std::string& err);
// $TERMINAL, then the desktop's own terminal, then common ones.
bool openTerminal(const std::string& dir, std::string& err);
std::string terminalName();

}  // namespace burrow::fs
