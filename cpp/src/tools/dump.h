// Normalized JSON dump of the game database, for diffing and tooling.
#pragma once

#include <string>

namespace rpg {
class Database;
}

namespace tools {

// Writes every map, event, page and command as JSON. `path` may be "-" for
// stdout. Returns false and fills `error` on failure.
bool dumpDatabase(rpg::Database &db, const std::string &path, std::string &error);

} // namespace tools
