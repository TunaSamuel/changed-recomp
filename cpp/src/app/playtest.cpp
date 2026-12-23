#include "app/playtest.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <sstream>
#include <string_view>

#include "game/game.h"
#include "platform/atomic_file.h"

namespace playtest {
namespace {

const char *const kActionNames[kGameplayActionCount] = {
    "Up", "Down", "Left", "Right", "Ok", "Cancel", "Shift", "Ctrl",
    "ButtonX", "ButtonY", "ButtonZ", "ButtonL", "ButtonR"};

int actionId(const std::string &name) {
    for (int i = 0; i < kGameplayActionCount; ++i)
        if (name == kActionNames[i]) return i;
    return -1;
}

void appendMaskNames(std::string &out, uint32_t mask) {
    bool first = true;
    for (int i = 0; i < kGameplayActionCount; ++i) {
        if ((mask & (1u << i)) == 0) continue;
        if (!first) out += ',';
        first = false;
        out += jsonQuote(kActionNames[i]);
    }
}

void skipSpaces(const std::string &s, size_t &p) {
    while (p < s.size() && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
}

size_t findKey(const std::string &line, const std::string &key) {
    const std::string pattern = "\"" + key + "\"";
    size_t pos = 0;
    while ((pos = line.find(pattern, pos)) != std::string::npos) {
        size_t after = pos + pattern.size();
        skipSpaces(line, after);
        if (after < line.size() && line[after] == ':') return after + 1;
        pos = after;
    }
    return std::string::npos;
}

bool parseIntField(const std::string &line, const std::string &key, long long &value, bool &found) {
    size_t p = findKey(line, key);
    if (p == std::string::npos) {
        found = false;
        return true;
    }
    skipSpaces(line, p);
    if (p >= line.size()) return false;
    const char *start = line.c_str() + p;
    char *end = nullptr;
    long long v = std::strtoll(start, &end, 10);
    if (end == start) return false;
    value = v;
    found = true;
    return true;
}

void appendUtf8(std::string &out, unsigned codepoint) {
    if (codepoint <= 0x7f) {
        out += static_cast<char>(codepoint);
    } else if (codepoint <= 0x7ff) {
        out += static_cast<char>(0xc0 | (codepoint >> 6));
        out += static_cast<char>(0x80 | (codepoint & 0x3f));
    } else {
        out += static_cast<char>(0xe0 | (codepoint >> 12));
        out += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (codepoint & 0x3f));
    }
}

bool parseStringAt(const std::string &line, size_t &p, std::string &out) {
    skipSpaces(line, p);
    if (p >= line.size() || line[p] != '"') return false;
    ++p;
    out.clear();
    while (p < line.size()) {
        char c = line[p++];
        if (c == '"') return true;
        if (c != '\\') {
            out += c;
            continue;
        }
        if (p >= line.size()) return false;
        char esc = line[p++];
        switch (esc) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
            if (p + 4 > line.size()) return false;
            unsigned cp = 0;
            for (int i = 0; i < 4; ++i) {
                char h = line[p++];
                cp <<= 4;
                if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                else return false;
            }
            appendUtf8(out, cp);
            break;
        }
        default: return false;
        }
    }
    return false;
}

bool parseStringField(const std::string &line, const std::string &key, std::string &value,
                      bool &found) {
    size_t p = findKey(line, key);
    if (p == std::string::npos) {
        found = false;
        return true;
    }
    found = true;
    return parseStringAt(line, p, value);
}

bool parseNameArray(const std::string &line, const std::string &key, uint32_t &mask,
                    std::string &error) {
    mask = 0;
    size_t p = findKey(line, key);
    if (p == std::string::npos) {
        error = "missing array for " + key;
        return false;
    }
    skipSpaces(line, p);
    if (p >= line.size() || line[p] != '[') {
        error = "missing array for " + key;
        return false;
    }
    ++p;
    while (true) {
        skipSpaces(line, p);
        if (p >= line.size()) {
            error = "unterminated array for " + key;
            return false;
        }
        if (line[p] == ']') return true;
        std::string name;
        if (!parseStringAt(line, p, name)) {
            error = "bad action name in " + key;
            return false;
        }
        int id = actionId(name);
        if (id < 0) {
            error = "unknown action " + name;
            return false;
        }
        mask |= (1u << id);
        skipSpaces(line, p);
        if (p < line.size() && line[p] == ',') {
            ++p;
            continue;
        }
        if (p < line.size() && line[p] == ']') return true;
        error = "expected , or ] in " + key;
        return false;
    }
}

std::string timestampText() {
    std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &tm);
    return buf;
}

} // namespace

std::string jsonQuote(const std::string &s) {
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

std::string maskText(uint32_t mask) {
    std::string out;
    for (int i = 0; i < kGameplayActionCount; ++i) {
        if ((mask & (1u << i)) == 0) continue;
        if (!out.empty()) out += ',';
        out += kActionNames[i];
    }
    return out.empty() ? "-" : out;
}

bool Recorder::open(const std::string &path, std::string &error) {
    out_.open(path, std::ios::binary | std::ios::trunc);
    if (!out_) {
        error = "cannot write record file " + path;
        return false;
    }
    return true;
}

void Recorder::writeHeader(const RecordHeader &h) {
    if (!out_) return;
    out_ << "{\"type\":\"record\",\"version\":1,\"seed\":" << h.seed
         << ",\"start\":" << jsonQuote(h.directStart ? "direct" : "title")
         << ",\"map\":" << h.mapId << ",\"x\":" << h.x << ",\"y\":" << h.y
         << ",\"save_slot\":" << h.saveSlot << ",\"save_count\":" << h.saveCount
         << ",\"save_dir\":" << jsonQuote(h.saveDir)
         << ",\"player_name\":" << jsonQuote(h.playerName)
         << ",\"guide_mode\":" << h.guideMode << "}\n";
}

void Recorder::writeInput(long long step, int frame, const InputMasks &masks) {
    if (!out_ || !masks.any()) return;
    std::string down, pressed;
    appendMaskNames(down, masks.down);
    appendMaskNames(pressed, masks.pressed);
    out_ << "{\"type\":\"input\",\"step\":" << step << ",\"frame\":" << frame << ",\"down\":["
         << down << "],\"pressed\":[" << pressed << "]}\n";
}

std::string sceneLine(long long step, int frame, const std::string &action, int slot) {
    std::ostringstream out;
    out << "{\"type\":\"scene\",\"step\":" << step << ",\"frame\":" << frame
        << ",\"action\":" << jsonQuote(action) << ",\"slot\":" << slot << "}";
    return out.str();
}

void Recorder::writeScene(long long step, int frame, const std::string &action, int slot) {
    if (!out_) return;
    out_ << sceneLine(step, frame, action, slot) << '\n';
}

void Recorder::writeEnd(long long steps, int frames) {
    if (!out_) return;
    out_ << "{\"type\":\"recording_end\",\"steps\":" << steps << ",\"frames\":" << frames << "}\n";
}

void Recorder::flush() {
    if (out_) out_.flush();
}

void Recorder::close() {
    if (out_) {
        out_.flush();
        out_.close();
    }
}

InputMasks ReplayData::at(long long step) const {
    auto it = inputs.find(step);
    return it == inputs.end() ? InputMasks{} : it->second;
}

bool loadReplay(const std::string &path, ReplayData &out, std::string &error) {
    out = ReplayData{};
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot read replay file " + path;
        return false;
    }
    std::string line;
    int lineNo = 0;
    bool foundHeader = false;
    while (std::getline(in, line)) {
        ++lineNo;
        while (!line.empty() && line.back() == '\r') line.pop_back();
        size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        std::string type;
        bool hasType = false;
        if (!parseStringField(line, "type", type, hasType) || !hasType) {
            error = path + ":" + std::to_string(lineNo) + ": missing line type";
            return false;
        }
        if (type == "record") {
            if (foundHeader) {
                error = path + ":" + std::to_string(lineNo) + ": duplicate record header";
                return false;
            }
            long long version = 0;
            bool found = false;
            if (!parseIntField(line, "version", version, found) || !found) {
                error = path + ":" + std::to_string(lineNo) + ": missing record version";
                return false;
            }
            if (version != 1) {
                error = path + ":" + std::to_string(lineNo) + ": unsupported record version " +
                        std::to_string(version);
                return false;
            }
            ReplayHeader &h = out.header;
            h.version = static_cast<int>(version);
            long long value = 0;
            if (parseIntField(line, "seed", value, found) && found) h.seed = static_cast<unsigned>(value);
            std::string start;
            if (!parseStringField(line, "start", start, found)) {
                error = path + ":" + std::to_string(lineNo) + ": bad start field";
                return false;
            }
            if (!found) {
                error = path + ":" + std::to_string(lineNo) + ": missing start mode";
                return false;
            }
            if (start == "direct") h.directStart = true;
            else if (start == "title") h.titleStart = true;
            else {
                error = path + ":" + std::to_string(lineNo) + ": bad start mode " + start;
                return false;
            }
            if (parseIntField(line, "map", value, found) && found) h.mapId = static_cast<int>(value);
            if (parseIntField(line, "x", value, found) && found) h.x = static_cast<int>(value);
            if (parseIntField(line, "y", value, found) && found) h.y = static_cast<int>(value);
            if (parseIntField(line, "save_slot", value, found) && found) h.saveSlot = static_cast<int>(value);
            if (!parseStringField(line, "save_dir", h.saveDir, found)) {
                error = path + ":" + std::to_string(lineNo) + ": bad save_dir field";
                return false;
            }
            if (!parseStringField(line, "player_name", h.playerName, found)) {
                error = path + ":" + std::to_string(lineNo) + ": bad player_name field";
                return false;
            }
            if (parseIntField(line, "guide_mode", value, found) && found) h.guideMode = static_cast<int>(value);
            foundHeader = true;
        } else if (type == "input") {
            long long step = 0;
            bool found = false;
            if (!parseIntField(line, "step", step, found) || !found) {
                error = path + ":" + std::to_string(lineNo) + ": input line has no step";
                return false;
            }
            InputMasks masks;
            std::string parseError;
            if (!parseNameArray(line, "down", masks.down, parseError) ||
                !parseNameArray(line, "pressed", masks.pressed, parseError)) {
                error = path + ":" + std::to_string(lineNo) + ": " + parseError;
                return false;
            }
            out.inputs[step] = masks;
        } else if (type == "recording_end") {
            long long value = 0;
            bool found = false;
            if (parseIntField(line, "steps", value, found) && found) out.endSteps = value;
            if (parseIntField(line, "frames", value, found) && found) out.endFrames = static_cast<int>(value);
        } else if (type == "map" || type == "cmd" || type == "text" || type == "choice" ||
                   type == "script" || type == "state" || type == "scene") {
            out.traceLines.push_back(line);
        }
    }
    if (in.bad()) {
        error = "cannot read replay file " + path;
        return false;
    }
    if (!foundHeader) {
        error = "replay file has no record header: " + path;
        return false;
    }
    if (out.header.directStart && (out.header.x < 0 || out.header.y < 0)) {
        error = "replay direct-start header needs x and y: " + path;
        return false;
    }
    return true;
}

namespace {

std::string clipLine(const std::string &line) {
    if (line.size() <= 300) return line;
    return line.substr(0, 297) + "...";
}

std::vector<std::string> splitTraceLines(const std::string &text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(line);
    }
    return lines;
}

} // namespace

ReplayVerifyResult verifyReplayTrace(const ReplayData &recording, const std::string &actualTrace,
                                     long long steps, int frames) {
    ReplayVerifyResult result;
    const std::vector<std::string> &recorded = recording.traceLines;
    std::vector<std::string> actual = splitTraceLines(actualTrace);
    const size_t common = std::min(recorded.size(), actual.size());
    for (size_t i = 0; i < common; ++i) {
        if (recorded[i] == actual[i]) {
            ++result.matched;
            continue;
        }
        result.report = "  line " + std::to_string(i + 1) + " differs\n" +
                        "  recorded: " + clipLine(recorded[i]) + "\n" +
                        "  replay:   " + clipLine(actual[i]);
        return result;
    }
    if (actual.size() < recorded.size()) {
        result.report = "  line " + std::to_string(actual.size() + 1) +
                        ": replay ended early\n  recorded: " + clipLine(recorded[actual.size()]);
        return result;
    }
    if (actual.size() > recorded.size()) {
        result.report = "  line " + std::to_string(recorded.size() + 1) +
                        ": replay has an extra line\n  replay:   " + clipLine(actual[recorded.size()]);
        return result;
    }
    if (recording.endSteps >= 0 && steps != recording.endSteps) {
        result.report = "  step count differs: recorded " + std::to_string(recording.endSteps) +
                        ", replay " + std::to_string(steps);
        return result;
    }
    if (recording.endFrames >= 0 && frames != recording.endFrames) {
        result.report = "  frame count differs: recorded " + std::to_string(recording.endFrames) +
                        ", replay " + std::to_string(frames);
        return result;
    }
    result.ok = true;
    result.report = std::to_string(recorded.size()) + " trace lines, " + std::to_string(steps) +
                    " steps, " + std::to_string(frames) + " frames match";
    return result;
}

void InputHistory::add(long long step, int frame, const InputMasks &masks) {
    if (!masks.any()) return;
    entries_.push_back(InputHistoryEntry{step, frame, masks});
    while (entries_.size() > kLimit) entries_.pop_front();
}

bool writeBugReport(const std::string &path, const game::Game &g, const ReportContext &ctx,
                    const InputHistory &history, std::string &error) {
    std::string out;
    auto line = [&](const std::string &text) {
        out += text;
        out += '\n';
    };
    line("Whiteout bug report");
    line("time: " + timestampText());
    line("data: " + ctx.dataDir);
    line("assets: " + ctx.assetDir);
    line("save dir: " + ctx.saveDir);
    line("config: " + ctx.configPath);
    line("seed: " + std::to_string(g.randomSeed));
    line("screen: " + ctx.screen);
    line("frame: " + std::to_string(g.frameCount) + "  step: " + std::to_string(ctx.step) +
         "  ui frame: " + std::to_string(ctx.uiFrame));
    if (!ctx.recordPath.empty()) line("recording: " + ctx.recordPath);
    if (!ctx.replayPath.empty()) line("replay: " + ctx.replayPath);

    if (g.map) {
        std::string mapName = g.map->displayName;
        if (mapName.empty()) {
            auto it = g.db.mapInfos.find(g.mapId);
            if (it != g.db.mapInfos.end()) mapName = it->second.name;
        }
        line("map: " + std::to_string(g.mapId) + " " + jsonQuote(mapName) + " " +
             std::to_string(g.map->width) + "x" + std::to_string(g.map->height));
    } else {
        line("map: " + std::to_string(g.mapId) + " (no map)");
    }
    line("player: x=" + std::to_string(g.playerX) + " y=" + std::to_string(g.playerY) +
         " dir=" + std::to_string(g.playerDir) + " real=" + std::to_string(g.playerMv.realX) + "," +
         std::to_string(g.playerMv.realY) + " pattern=" + std::to_string(g.playerMv.pattern) +
         " moving=" + (g.playerMoving() ? "1" : "0") +
         " through=" + (g.playerThrough ? "1" : "0") +
         " transparent=" + (g.playerMv.transparent ? "1" : "0"));
    line("camera: display=" + std::to_string(g.displayX) + "," + std::to_string(g.displayY) +
         " parallax=" + std::to_string(g.parallaxX) + "," + std::to_string(g.parallaxY) +
         " fade=" + std::to_string(static_cast<int>(std::lround(g.fade))) +
         " graphics_brightness=" +
         std::to_string(static_cast<int>(std::lround(g.graphicsBrightness))));
    line("transfer: phase=" + std::to_string(g.transferPhase) +
         " timer=" + std::to_string(g.transferTimer) +
         " fade_in=" + (g.transferFadeIn ? "1" : "0") +
         " needs_switch=" + (g.transferNeedsSwitch ? "1" : "0") +
         " queued=" + (g.queuedTransfer ? "1" : "0"));
    line("timing: not_movable=" + std::string(g.isNotMovable ? "1" : "0") +
         " speeded=" + (g.isSpeeded ? "1" : "0") +
         " all_right=" + std::to_string(g.isAllRight) +
         " skip_held=" + (g.skipHeld ? "1" : "0") +
         " ratios=" + std::to_string(g.speedRatioActual) + "," +
         std::to_string(g.speedRatioSkipActual) + "," + std::to_string(g.speedRatioPlayerActual) +
         " fade_io_event=" + std::to_string(g.fadeIOEventId) +
         " save_count=" + std::to_string(g.saveCount));
    const game::Interpreter &ip = g.mapInterp;
    line("interpreter: running=" + std::string(ip.running ? "1" : "0") +
         " event=" + std::to_string(ip.eventId) +
         " map=" + std::to_string(ip.mapId) +
         " original_event=" + std::to_string(ip.originalEventId) +
         " index=" + std::to_string(ip.index) + "/" + std::to_string(ip.list.size()) +
         " depth=" + std::to_string(ip.depth) +
         " wait=" + std::to_string(ip.waitCount) +
         " message_waiting=" + (ip.messageWaiting ? "1" : "0") +
         " moving_target=" + std::to_string(ip.movingTarget));
    std::string message;
    for (size_t i = 0; i < g.messageBox.lines.size(); ++i) {
        if (i) message += " / ";
        message += g.messageBox.lines[i];
    }
    if (message.size() > 160) message = message.substr(0, 157) + "...";
    line("message: active=" + std::string(g.messageBox.active ? "1" : "0") +
         " page=" + std::to_string(g.messageBox.page) +
         " chars=" + std::to_string(g.messageBox.charsShown) + "/" +
         std::to_string(g.messageBox.pageChars) +
         " done=" + (g.messageBox.done ? "1" : "0") +
         " choice_active=" + (g.choiceBox.active ? "1" : "0") +
         " choice_cursor=" + std::to_string(g.choiceBox.cursor) +
         " number_active=" + (g.numberInput.active ? "1" : "0") +
         (message.empty() ? "" : " text=" + jsonQuote(message)));
    line("screen effects: tone_frames=" + std::to_string(g.toneFrames) +
         " flash_frames=" + std::to_string(g.flashFrames) +
         " flash_a=" + std::to_string(g.flashA) +
         " shake_frames=" + std::to_string(g.shakeFrames) +
         " weather=" + std::to_string(g.weatherType) + "/" + std::to_string(g.weatherPower) +
         " pictures=" + std::to_string(g.pictures.size()) +
         " events=" + std::to_string(g.events.size()) +
         " animations=" + std::to_string(g.animations.size()));

    {
        std::string text;
        int shown = 0, total = 0;
        for (size_t i = 1; i < g.switches.size(); ++i) {
            if (!g.switches[i]) continue;
            ++total;
            if (shown < 200) {
                if (shown) text += ',';
                text += std::to_string(i);
                ++shown;
            }
        }
        if (total > shown) text += " ... (+" + std::to_string(total - shown) + " more)";
        line("switches on (" + std::to_string(total) + "): " + (text.empty() ? "-" : text));
    }
    {
        std::string text;
        int shown = 0, total = 0;
        for (size_t i = 1; i < g.variables.size(); ++i) {
            if (g.variables[i] == 0) continue;
            ++total;
            if (shown < 200) {
                if (shown) text += ' ';
                text += std::to_string(i) + "=" + std::to_string(g.variables[i]);
                ++shown;
            }
        }
        if (total > shown) text += " ... (+" + std::to_string(total - shown) + " more)";
        line("variables nonzero (" + std::to_string(total) + "): " + (text.empty() ? "-" : text));
    }
    {
        std::string text;
        int shown = 0, total = 0;
        for (const auto &kv : g.selfSwitches) {
            if (!kv.second) continue;
            ++total;
            if (shown < 200) {
                if (shown) text += ' ';
                text += kv.first;
                ++shown;
            }
        }
        if (total > shown) text += " ... (+" + std::to_string(total - shown) + " more)";
        line("self switches on (" + std::to_string(total) + "): " + (text.empty() ? "-" : text));
    }

    const auto &imageErrors = g.assets.imageErrors();
    const auto &soundErrors = g.assets.soundErrors();
    const size_t warningCount = imageErrors.size() + soundErrors.size();
    line("asset warnings: " + (warningCount == 0 ? std::string("none")
                                                  : std::to_string(warningCount)));
    size_t shownWarnings = 0;
    for (const auto &kv : imageErrors) {
        if (shownWarnings >= 40) break;
        line("  image " + kv.first + ": " + kv.second);
        ++shownWarnings;
    }
    for (const auto &kv : soundErrors) {
        if (shownWarnings >= 40) break;
        line("  sound " + kv.first + ": " + kv.second);
        ++shownWarnings;
    }
    if (warningCount > shownWarnings)
        line("  ... and " + std::to_string(warningCount - shownWarnings) + " more");

    line("recent input (" + std::to_string(history.entries().size()) +
         " nonzero step(s), newest last):");
    if (history.entries().empty()) {
        line("  -");
    } else {
        for (const InputHistoryEntry &e : history.entries()) {
            line("  step " + std::to_string(e.step) + " frame " + std::to_string(e.frame) +
                 " down=" + maskText(e.masks.down) + " pressed=" + maskText(e.masks.pressed));
        }
    }
    return platform::writeFileAtomic(path, out, error);
}

} // namespace playtest
