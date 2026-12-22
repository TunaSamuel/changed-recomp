// Data self-check: every .rvdata file decodes and every command code is known.
#pragma once

#include <string>

namespace game {
struct Game;
}

namespace tools {

// Decodes every `.rvdata` file in `dir`, loads every map in MapInfos and scans
// every event page. Prints a report. Returns true when all checks pass.
bool checkData(game::Game &g, const std::string &dir, std::string &error);

} // namespace tools
