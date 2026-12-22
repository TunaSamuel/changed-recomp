// Finding the player's game copy and remembering its folder.
//
// The port ships no game data, art or sound. It plays whatever copy the player
// points it at, so a game update is used without a new port build.
#pragma once

#include <map>
#include <string>

namespace platform {

// Folder of the running program.
std::string executableDir();

// Per-user folder for settings: $XDG_CONFIG_HOME/changed or ~/.config/changed
// on Linux, %APPDATA%/ChangedNative on Windows.
std::string configDir();

std::string absolutePath(const std::string &path);

// True when `dir` holds System.rvdata or Data/System.rvdata.
bool isGameDataDir(const std::string &dir);

// Full path of the folder that holds System.rvdata: `dir` itself or its Data
// subfolder. Returns "" when neither has System.rvdata.
std::string resolveGameDataDir(const std::string &dir);

// True when `dir` has Graphics/ and Audio/ next to the data files.
bool hasGraphicsAndAudio(const std::string &dir);

// Finds the folder that holds Graphics/ and Audio/. An explicit folder wins.
// Otherwise it checks the data folder, its parent when it is named Data, the
// folder of the program, and the parent of that folder. Returns "" when none
// has both folders.
std::string findAssetsDir(const std::string &dataDir, const std::string &explicitDir);

// Reads and writes simple `key=value` settings files. Missing keys are kept as
// they are, so newer settings survive a write from an older build. Writes use
// a temporary file and rename.
bool readConfig(const std::string &path, std::map<std::string, std::string> &values);
bool writeConfig(const std::string &path, const std::map<std::string, std::string> &values);

// Finds the data folder, in this order: the explicit folder, the "data" key in
// the settings, $CHANGED_DATA, the current folder, its parent, and the program
// folder with its parents. Each place can hold System.rvdata or
// Data/System.rvdata. Returns the full path of the folder that holds
// System.rvdata, or "" when nothing is found.
std::string findGameData(const std::string &explicitDir,
                         const std::map<std::string, std::string> &config);

} // namespace platform
