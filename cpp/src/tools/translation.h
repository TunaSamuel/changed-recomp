// Translation JSON generator.
//
// Lists every displayed string in the game data in order (title labels, then
// maps by ID, then common events) and writes a JSON file with an empty
// "translation" field for each string. Running it again over an existing file
// keeps finished translations and adds strings that an update introduced.
#pragma once

#include <string>

namespace rpg {
class Database;
}

namespace tools {

struct TranslationReport {
    int total = 0;       // strings in the written JSON
    int added = 0;       // strings that were not in the old JSON
    int translated = 0;  // strings with a non-empty translation
    int obsolete = 0;    // old strings the game no longer contains
};

// Collects the game text, merges an existing JSON file at `path` (if any) and
// writes the result back to `path`. With `printList`, prints each string in
// order to stdout as well. Returns false and fills `error` on failure; a
// malformed existing file is left untouched.
bool writeTranslationJson(rpg::Database &db, const std::string &path,
                          TranslationReport &report, std::string &error,
                          bool printList = true);

} // namespace tools
