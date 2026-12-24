#include "translation.h"

#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "game/translation.h"
#include "platform/atomic_file.h"
#include "rpg/rpg.h"

namespace tools {
namespace {

std::string quoteJson(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    out += '"';
    return out;
}

// ---------------------------------------------------------------------------
// Text collection
// ---------------------------------------------------------------------------
struct Entry {
    std::string where;
    std::string source;
    std::string translation;
    bool obsolete = false;
    bool isNew = false;
};

bool isBlank(const std::string &s) {
    for (unsigned char c : s)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return false;
    return true;
}

struct TextList {
    std::vector<Entry> entries;
    std::map<std::string, size_t> index;   // source -> first entry

    void add(const std::string &source, const std::string &where) {
        if (isBlank(source)) return;
        if (index.count(source)) return;
        Entry e;
        e.where = where;
        e.source = source;
        index[source] = entries.size();
        entries.push_back(std::move(e));
    }

    void addCommands(const std::vector<rpg::EventCommand> &list, const std::string &where) {
        for (const rpg::EventCommand &c : list) {
            if (c.code == 401 || c.code == 405) {
                // Show Text line / Show Scrolling Text line.
                add(c.s(0), where);
            } else if (c.code == 102) {
                // Show Choices: parameter 0 is the array of choice labels.
                VPtr choices = c.v(0);
                if (choices && choices->type == Value::ARRAY) {
                    for (const VPtr &choice : choices->items)
                        if (choice && choice->type == Value::STR) add(choice->s, where);
                }
            }
        }
    }
};

void collectText(rpg::Database &db, TextList &out) {
    // Title screen labels from System.rvdata @terms.
    if (!db.system.newGameLabel.empty())
        out.add(db.system.newGameLabel, "title: new game");
    if (!db.system.continueLabel.empty())
        out.add(db.system.continueLabel, "title: continue");
    if (!db.system.shutdownLabel.empty())
        out.add(db.system.shutdownLabel, "title: shutdown");

    int maxMapId = 0;
    for (const auto &kv : db.mapInfos)
        if (kv.first > maxMapId) maxMapId = kv.first;
    for (int id = 1; id <= maxMapId; ++id) {
        const rpg::MapData *m = db.map(id);
        if (!m) {
            db.releaseMapsExcept(0);
            continue;
        }
        const std::string mapTag = "map " + std::to_string(m->id);
        for (const auto &kv : m->events) {
            const rpg::EventData &ev = kv.second;
            for (size_t pi = 0; pi < ev.pages.size(); ++pi) {
                const std::string where = mapTag + " event " + std::to_string(ev.id) +
                                          " page " + std::to_string(pi + 1);
                out.addCommands(ev.pages[pi].list, where);
            }
        }
        db.releaseMapsExcept(0);
    }
    for (size_t i = 1; i < db.commonEvents.size(); ++i) {
        const rpg::CommonEvent &ce = db.commonEvents[i];
        const int id = ce.id > 0 ? ce.id : static_cast<int>(i);
        out.addCommands(ce.list, "common event " + std::to_string(id));
    }
}

bool readExisting(const std::string &path, std::vector<Entry> &oldEntries, std::string &error) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return true;   // first run
    std::vector<game::TranslationEntry> rows;
    if (!game::readTranslationJson(path, rows, error)) return false;
    for (game::TranslationEntry &row : rows) {
        Entry e;
        e.where = std::move(row.where);
        e.source = std::move(row.source);
        e.translation = std::move(row.translation);
        oldEntries.push_back(std::move(e));
    }
    return true;
}

std::string buildJson(const rpg::Database &db, const std::vector<Entry> &entries) {
    std::string out;
    out += "{\n";
    out += "  \"format\": 1,\n";
    out += "  \"game\": " + quoteJson(db.system.gameTitle) + ",\n";
    out += "  \"version_id\": " + std::to_string(db.system.versionId) + ",\n";
    out += "  \"strings\": [\n";
    for (size_t i = 0; i < entries.size(); ++i) {
        const Entry &e = entries[i];
        out += "    {\n";
        out += "      \"where\": " + quoteJson(e.where) + ",\n";
        out += "      \"source\": " + quoteJson(e.source) + ",\n";
        out += "      \"translation\": " + quoteJson(e.translation);
        if (e.obsolete) out += ",\n      \"obsolete\": true";
        out += "\n    }";
        out += (i + 1 < entries.size()) ? ",\n" : "\n";
    }
    out += "  ]\n";
    out += "}\n";
    return out;
}

} // namespace

bool writeTranslationJson(rpg::Database &db, const std::string &path,
                          TranslationReport &report, std::string &error, bool printList) {
    report = TranslationReport{};
    TextList current;
    collectText(db, current);

    std::vector<Entry> oldEntries;
    if (!readExisting(path, oldEntries, error)) return false;

    // Rows written with the visible text (no message codes or centring
    // spaces) still belong to their game string, so a merge keeps their
    // translation and moves them to the exact source the game uses.
    std::unordered_map<std::string, std::string> currentVisible;
    for (const Entry &e : current.entries) {
        std::string key = game::translationVisibleKey(e.source);
        if (!key.empty() && !currentVisible.count(key)) currentVisible[key] = e.source;
    }

    std::vector<Entry> out;
    std::unordered_map<std::string, size_t> oldRow;
    for (Entry &e : oldEntries) {
        if (!current.index.count(e.source)) {
            auto visible = currentVisible.find(game::translationVisibleKey(e.source));
            if (visible != currentVisible.end()) e.source = visible->second;
        }
        auto found = oldRow.find(e.source);
        if (found != oldRow.end()) {
            // Duplicate rows in an edited file: keep the first row and take
            // the translation from a later row if the first one is empty.
            Entry &kept = out[found->second];
            if (kept.translation.empty() && !e.translation.empty())
                kept.translation = e.translation;
            continue;
        }
        if (!current.index.count(e.source)) {
            e.obsolete = true;
            ++report.obsolete;
        } else {
            e.obsolete = false;
            if (e.where.empty())
                e.where = current.entries[current.index[e.source]].where;
        }
        oldRow[e.source] = out.size();
        out.push_back(std::move(e));
    }
    for (const Entry &e : current.entries) {
        if (oldRow.count(e.source)) continue;
        Entry added = e;
        added.isNew = true;
        out.push_back(std::move(added));
        ++report.added;
    }
    for (const Entry &e : out)
        if (!e.translation.empty()) ++report.translated;
    report.total = static_cast<int>(out.size());

    const std::string json = buildJson(db, out);
    // Create missing output folders (for example Translations/ in a new game
    // folder) so the command in the tutorial and package READMEs works as is.
    std::error_code ec;
    std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    if (!platform::writeFileAtomic(path, json, error)) return false;

    if (printList) {
        for (size_t i = 0; i < out.size(); ++i) {
            const Entry &e = out[i];
            if (e.obsolete)
                std::printf("%5zu [old %s] %s", i + 1, e.where.c_str(), e.source.c_str());
            else if (e.isNew)
                std::printf("%5zu [new %s] %s", i + 1, e.where.c_str(), e.source.c_str());
            else
                std::printf("%5zu [%s] %s", i + 1, e.where.c_str(), e.source.c_str());
            if (!e.translation.empty()) std::printf("  => %s", e.translation.c_str());
            std::printf("\n");
        }
        std::printf("translation: %d strings (%d new, %d translated, %d obsolete) -> %s\n",
                    report.total, report.added, report.translated, report.obsolete,
                    path.c_str());
    }
    return true;
}

} // namespace tools
