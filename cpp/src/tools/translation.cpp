#include "translation.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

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
// Small JSON reader for the generator's own files (no outside dependency).
// ---------------------------------------------------------------------------
struct JsonValue {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    std::string text;
    bool boolean = false;
    std::vector<JsonValue> items;
    std::vector<std::pair<std::string, JsonValue>> members;

    const JsonValue *get(const std::string &key) const {
        for (const auto &member : members)
            if (member.first == key) return &member.second;
        return nullptr;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string &text) : text_(text) {}

    bool parse(JsonValue &out, std::string &error) {
        skip();
        if (!value(out)) {
            error = error_.empty() ? "invalid JSON" : error_;
            return false;
        }
        skip();
        if (pos_ != text_.size()) {
            error = "invalid JSON: trailing characters";
            return false;
        }
        return true;
    }

private:
    const std::string &text_;
    size_t pos_ = 0;
    std::string error_;

    void skip() {
        while (pos_ < text_.size() &&
               (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n' ||
                text_[pos_] == '\r'))
            ++pos_;
    }

    bool fail(const std::string &why) {
        if (error_.empty()) error_ = "invalid JSON: " + why;
        return false;
    }

    static void appendUtf8(std::string &out, unsigned cp) {
        if (cp <= 0x7F) {
            out += static_cast<char>(cp);
        } else if (cp <= 0x7FF) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp <= 0xFFFF) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool hex4(unsigned &cp) {
        if (pos_ + 4 > text_.size()) return fail("bad unicode escape");
        cp = 0;
        for (int i = 0; i < 4; ++i) {
            char h = text_[pos_++];
            cp <<= 4;
            if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
            else return fail("bad unicode escape");
        }
        return true;
    }

    bool string(std::string &out) {
        if (pos_ >= text_.size() || text_[pos_] != '"') return fail("expected string");
        ++pos_;
        out.clear();
        while (pos_ < text_.size()) {
            unsigned char c = static_cast<unsigned char>(text_[pos_++]);
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= text_.size()) return fail("bad escape");
                char e = text_[pos_++];
                switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        // JSON writes characters above U+FFFF as a surrogate pair.
                        if (pos_ + 2 > text_.size() || text_[pos_] != '\\' ||
                            text_[pos_ + 1] != 'u')
                            return fail("bad unicode escape");
                        pos_ += 2;
                        unsigned low = 0;
                        if (!hex4(low)) return false;
                        if (low < 0xDC00 || low > 0xDFFF) return fail("bad unicode escape");
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return fail("bad unicode escape");
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return fail("bad escape");
                }
            } else {
                if (c < 0x20) return fail("control character in string");
                out += static_cast<char>(c);
            }
        }
        return fail("unterminated string");
    }

    bool value(JsonValue &v) {
        skip();
        if (pos_ >= text_.size()) return fail("unexpected end of file");
        char c = text_[pos_];
        if (c == '{') {
            ++pos_;
            v.type = JsonValue::Object;
            skip();
            if (pos_ < text_.size() && text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            while (true) {
                skip();
                std::string key;
                if (!string(key)) return false;
                skip();
                if (pos_ >= text_.size() || text_[pos_] != ':') return fail("expected ':'");
                ++pos_;
                JsonValue member;
                if (!value(member)) return false;
                v.members.emplace_back(std::move(key), std::move(member));
                skip();
                if (pos_ >= text_.size()) return fail("unterminated object");
                if (text_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (text_[pos_] == '}') {
                    ++pos_;
                    return true;
                }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            ++pos_;
            v.type = JsonValue::Array;
            skip();
            if (pos_ < text_.size() && text_[pos_] == ']') {
                ++pos_;
                return true;
            }
            while (true) {
                JsonValue item;
                if (!value(item)) return false;
                v.items.push_back(std::move(item));
                skip();
                if (pos_ >= text_.size()) return fail("unterminated array");
                if (text_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (text_[pos_] == ']') {
                    ++pos_;
                    return true;
                }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            v.type = JsonValue::String;
            return string(v.text);
        }
        if (text_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            v.type = JsonValue::Bool;
            v.boolean = true;
            return true;
        }
        if (text_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            v.type = JsonValue::Bool;
            v.boolean = false;
            return true;
        }
        if (text_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            v.type = JsonValue::Null;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            auto digit = [&]() {
                return pos_ < text_.size() &&
                       std::isdigit(static_cast<unsigned char>(text_[pos_]));
            };
            size_t start = pos_;
            if (text_[pos_] == '-') ++pos_;
            if (!digit()) return fail("bad number");
            if (text_[pos_] == '0') {
                ++pos_;
                if (digit()) return fail("bad number");
            } else {
                while (digit()) ++pos_;
            }
            if (pos_ < text_.size() && text_[pos_] == '.') {
                ++pos_;
                if (!digit()) return fail("bad number");
                while (digit()) ++pos_;
            }
            if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
                ++pos_;
                if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
                if (!digit()) return fail("bad number");
                while (digit()) ++pos_;
            }
            v.type = JsonValue::Number;
            v.text = text_.substr(start, pos_ - start);
            return true;
        }
        return fail("unexpected character");
    }
};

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
    std::ifstream in(path, std::ios::binary);
    if (!in) return true;   // first run
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.empty()) return true;
    JsonValue root;
    JsonParser parser(text);
    std::string parseError;
    if (!parser.parse(root, parseError)) {
        error = path + ": " + parseError;
        return false;
    }
    if (root.type != JsonValue::Object) {
        error = path + ": the top level must be a JSON object";
        return false;
    }
    const JsonValue *strings = root.get("strings");
    if (!strings || strings->type != JsonValue::Array) {
        error = path + ": missing the \"strings\" array";
        return false;
    }
    for (const JsonValue &item : strings->items) {
        if (item.type != JsonValue::Object) {
            error = path + ": every entry in \"strings\" must be an object";
            return false;
        }
        const JsonValue *source = item.get("source");
        if (!source || source->type != JsonValue::String) {
            error = path + ": an entry has no \"source\" string";
            return false;
        }
        Entry e;
        e.source = source->text;
        if (const JsonValue *translation = item.get("translation");
            translation && translation->type == JsonValue::String)
            e.translation = translation->text;
        if (const JsonValue *where = item.get("where"); where && where->type == JsonValue::String)
            e.where = where->text;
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

    std::vector<Entry> out;
    std::unordered_map<std::string, size_t> oldRow;
    for (Entry &e : oldEntries) {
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
        } else if (e.where.empty()) {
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
