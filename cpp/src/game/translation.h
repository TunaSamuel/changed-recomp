// Translation JSON files.
//
// `rmvx --translation-json FILE` writes a JSON file with a "source" string and
// an empty "translation" string for every text line in the game data. At run
// time Whiteout loads one such file when Game.ini selects a language and shows
// the translated text instead of the original text.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace game {

struct TranslationEntry {
    std::string where;
    std::string source;
    std::string translation;
    bool obsolete = false;
};

// Reads the "strings" array of a translation JSON file (format 1 as written by
// rmvx --translation-json). An empty file has no entries. Returns false and
// fills `error` when the file cannot be read or the JSON is malformed.
bool readTranslationJson(const std::string &path, std::vector<TranslationEntry> &entries,
                         std::string &error);

// Text used to find a translation row when the exact source does not match:
// message control codes (\C[1], \|, \V[5], ...) are dropped, \n and \r
// count as a space, runs of spaces count as one space, and the ends are
// trimmed. So a hand-written row may use the plain line text without codes or
// centring spaces. Empty when nothing visible is left.
std::string translationVisibleKey(const std::string &text);

// Display text loaded from one translation JSON file: raw game text -> the
// text shown to the player. Obsolete rows and empty translations are skipped.
struct TranslationTable {
    std::map<std::string, std::string> entries;
    // The same rows keyed by translationVisibleKey(source). Only used when
    // entries has no row for the exact source text.
    std::map<std::string, std::string> visibleEntries;
    std::string language;   // value of [Whiteout] Language in Game.ini
    std::string path;       // JSON file that was loaded; empty when off
    int strings = 0;        // usable translated strings

    bool active() const { return !entries.empty(); }
    // Returns the translated text for `source`, or `source` itself when the
    // table has no translation for it. An exact source row wins; otherwise a
    // row for the same visible text is used.
    std::string translate(const std::string &source) const;
};

// True when `language` is empty or one of the "no translation" values (`off`,
// `none`, `original`; case does not matter).
bool translationDisabled(const std::string &language);

// Turns the [Whiteout] Language value into the path of a JSON file. An
// absolute path is used as it is. A relative path or language name is checked
// in the game folder, the data folder and the settings folder, then in each of
// their Translations/ subfolders. A name without ".json" gets that suffix
// added. Returns "" when no file is found.
std::string findTranslationFile(const std::string &language, const std::string &dataDir,
                                const std::string &settingsDir);

// Loads one translation JSON file into `table`. Returns false and fills `error`
// on a missing or malformed file; on success `table.strings` holds the number
// of usable translations.
bool loadTranslationFile(const std::string &path, const std::string &language,
                         TranslationTable &table, std::string &error);

} // namespace game
