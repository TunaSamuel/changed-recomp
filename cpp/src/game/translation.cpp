#include "game/translation.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>

namespace game {
namespace {

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string lowerCopy(const std::string &s) {
    std::string out = s;
    for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// ---------------------------------------------------------------------------
// Small JSON reader for translation files (no outside dependency).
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

bool isRegularFile(const std::string &path) {
    if (path.empty()) return false;
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

} // namespace

std::string translationVisibleKey(const std::string &text) {
    std::string out;
    bool pendingSpace = false;
    for (size_t i = 0; i < text.size();) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == '\\') {
            if (i + 1 >= text.size()) {
                ++i;
                continue;
            }
            char code = text[i + 1];
            i += 2;
            if (code == 'n' || code == 'r') {   // explicit line break
                if (!out.empty()) pendingSpace = true;
                continue;
            }
            if (code == 'C' || code == 'I' || code == 'S' || code == 'Z' ||
                code == 'K' || code == 'V' || code == 'N') {
                if (i < text.size() && text[i] == '[') {
                    size_t close = text.find(']', i + 1);
                    i = close == std::string::npos ? text.size() : close + 1;
                } else {
                    while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
                }
            }
            continue;   // \| \> \! \. \G, \\ and other codes are dropped
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!out.empty()) pendingSpace = true;
            ++i;
            continue;
        }
        if (pendingSpace) {
            out += ' ';
            pendingSpace = false;
        }
        out += static_cast<char>(c);
        ++i;
    }
    return out;
}

std::string TranslationTable::translate(const std::string &source) const {
    auto it = entries.find(source);
    if (it != entries.end() && !it->second.empty()) return it->second;
    std::string key = translationVisibleKey(source);
    if (!key.empty()) {
        auto visible = visibleEntries.find(key);
        if (visible != visibleEntries.end() && !visible->second.empty()) return visible->second;
    }
    return source;
}

bool translationDisabled(const std::string &language) {
    std::string value = lowerCopy(trim(language));
    return value.empty() || value == "off" || value == "none" || value == "original";
}

bool readTranslationJson(const std::string &path, std::vector<TranslationEntry> &entries,
                         std::string &error) {
    entries.clear();
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open " + path;
        return false;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // Accept files saved as UTF-8 with a byte order mark (Notepad, many editors).
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
        text.erase(0, 3);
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
    if (const JsonValue *format = root.get("format")) {
        if (format->type != JsonValue::Number || format->text != "1") {
            error = path + ": unsupported translation format (expected 1)";
            return false;
        }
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
        TranslationEntry e;
        e.source = source->text;
        if (const JsonValue *translation = item.get("translation");
            translation && translation->type == JsonValue::String)
            e.translation = translation->text;
        if (const JsonValue *where = item.get("where"); where && where->type == JsonValue::String)
            e.where = where->text;
        if (const JsonValue *obsolete = item.get("obsolete");
            obsolete && obsolete->type == JsonValue::Bool)
            e.obsolete = obsolete->boolean;
        entries.push_back(std::move(e));
    }
    return true;
}

std::string findTranslationFile(const std::string &language, const std::string &dataDir,
                                const std::string &settingsDir) {
    std::string lang = trim(language);
    if (translationDisabled(lang)) return "";
    std::string name = lang;
    std::string lower = lowerCopy(name);
    if (lower.size() < 5 || lower.compare(lower.size() - 5, 5, ".json") != 0) name += ".json";

    std::filesystem::path named(name);
    named.make_preferred();
    if (named.is_absolute()) {
        std::string absolute = named.string();
        return isRegularFile(absolute) ? absolute : "";
    }

    std::vector<std::string> roots;
    std::filesystem::path dataPath(dataDir);
    std::string gameRoot = dataDir;
    if (dataPath.has_parent_path() && lowerCopy(dataPath.filename().string()) == "data")
        gameRoot = dataPath.parent_path().string();
    if (!gameRoot.empty()) roots.push_back(gameRoot);
    if (!dataDir.empty() && dataDir != gameRoot) roots.push_back(dataDir);
    if (!settingsDir.empty()) roots.push_back(settingsDir);

    std::string seen;
    for (const std::string &root : roots) {
        if (root == seen) continue;
        seen = root;
        for (const char *sub : {"", "Translations"}) {
            std::filesystem::path candidate = std::filesystem::path(root);
            if (sub[0] != '\0') candidate /= sub;
            candidate /= named;
            candidate.make_preferred();
            std::string path = candidate.string();
            if (isRegularFile(path)) return path;
        }
    }
    return "";
}

bool loadTranslationFile(const std::string &path, const std::string &language,
                         TranslationTable &table, std::string &error) {
    table = TranslationTable{};
    table.language = language;
    std::vector<TranslationEntry> rows;
    if (!readTranslationJson(path, rows, error)) return false;
    table.path = path;
    for (const TranslationEntry &row : rows) {
        if (row.obsolete || row.translation.empty()) continue;
        auto it = table.entries.find(row.source);
        if (it == table.entries.end() || it->second.empty())
            table.entries[row.source] = row.translation;
        std::string key = translationVisibleKey(row.source);
        if (!key.empty()) {
            auto visible = table.visibleEntries.find(key);
            if (visible == table.visibleEntries.end() || visible->second.empty())
                table.visibleEntries[key] = row.translation;
        }
    }
    table.strings = static_cast<int>(table.entries.size());
    return true;
}

} // namespace game
