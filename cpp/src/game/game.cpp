#include "game.h"

#include "asset/png_write.h"
#include "game/message_text.h"
#include "platform/atomic_file.h"
#include "rgss/inflate.h"
#include "rgss/marshal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string_view>

namespace game {

// ---- Ruby 1.8.1 MT19937 Kernel#rand (RGSS2) ------------------------------
// Adapted from Ruby 1.8.1 random.c (Ruby License or BSD-2-Clause). The
// Mersenne Twister is by Takuji Nishimura and Makoto Matsumoto.
static uint32_t rubyMtState[624];
static int rubyMtLeft = 1;
static int rubyMtInit = 0;
static uint32_t *rubyMtNext = rubyMtState;

static void rubyMtInitGenrand(uint32_t s) {
    rubyMtState[0] = s & 0xffffffffu;
    for (int j = 1; j < 624; ++j) {
        rubyMtState[j] = 1812433253u * (rubyMtState[j - 1] ^ (rubyMtState[j - 1] >> 30)) + static_cast<uint32_t>(j);
        rubyMtState[j] &= 0xffffffffu;
    }
    rubyMtLeft = 1;
    rubyMtInit = 1;
}

static void rubyMtNextState() {
    if (!rubyMtInit) rubyMtInitGenrand(5489u);
    rubyMtLeft = 624;
    rubyMtNext = rubyMtState;
    uint32_t *p = rubyMtState;
    int j;
    for (j = 624 - 397 + 1; --j; ++p)
        *p = p[397] ^ ((p[0] & 0x80000000u) | (p[1] & 0x7fffffffu)) >> 1 ^
             (p[1] & 1u ? 0x9908b0dfu : 0u);
    for (j = 397; --j; ++p)
        *p = p[397 - 624] ^ ((p[0] & 0x80000000u) | (p[1] & 0x7fffffffu)) >> 1 ^
             (p[1] & 1u ? 0x9908b0dfu : 0u);
    *p = p[397 - 624] ^ ((p[0] & 0x80000000u) | (rubyMtState[0] & 0x7fffffffu)) >> 1 ^
         (rubyMtState[0] & 1u ? 0x9908b0dfu : 0u);
}

static uint32_t rubyGenrandInt32() {
    if (--rubyMtLeft == 0) rubyMtNextState();
    uint32_t y = *rubyMtNext++;
    y ^= (y >> 11);
    y ^= (y << 7) & 0x9d2c5680u;
    y ^= (y << 15) & 0xefc60000u;
    y ^= (y >> 18);
    return y;
}

void seedRubyRandom(unsigned long seed) {
    rubyMtInitGenrand(static_cast<uint32_t>(seed));
}

int rubyRandInt(int max) {
    if (max <= 0) return 0;
    // Ruby 1.8.1: val = max * genrand_real(); genrand_real is one tempered
    // word divided by 2^32, and assignment to long truncates toward zero.
    double real = static_cast<double>(rubyGenrandInt32()) * (1.0 / 4294967296.0);
    return static_cast<int>(static_cast<long>(max * real));
}


// Game_Player::CENTER_X / CENTER_Y: screen centre in 1/256 tile units.
constexpr int kCenterX = (544 / 2 - 16) * 8;
constexpr int kCenterY = (416 / 2 - 16) * 8;

// Quotes a UTF-8 string for the stable JSON trace and dump output.
static std::string jsonQuote(const std::string &s) {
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

// RGSS Color and Tone values hold four little-endian doubles (r, g, b, a or
// r, g, b, gray).
static bool readColorTone(const VPtr &v, double out[4]) {
    if (!v || (v->type != Value::USERDEF && v->type != Value::USERMARSHAL)) return false;
    if ((v->s != "Color" && v->s != "Tone") || v->bytes.size() < 32) return false;
    for (int k = 0; k < 4; ++k) {
        double d = 0;
        std::memcpy(&d, v->bytes.data() + k * 8, 8);
        out[k] = d;
    }
    return true;
}

static std::string saveEscape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '%') out += "%25";
        else if (c == '\n') out += "%0A";
        else if (c == '\r') out += "%0D";
        else out += static_cast<char>(c);
    }
    return out;
}

static std::string replaceAll(std::string text, const std::string &from, const std::string &to) {
    if (from.empty()) return text;
    size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, from.size(), to);
        pos += to.size();
    }
    return text;
}

static std::string trimText(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

static std::vector<std::string> parseCallArgs(const std::string &args) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    for (size_t i = 0; i < args.size(); ++i) {
        char c = args[i];
        if (quoted) {
            if (c == '\\' && i + 1 < args.size()) cur += args[++i];
            else if (c == '"') quoted = false;
            else cur += c;
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            out.push_back(trimText(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(trimText(cur));
    return out;
}

static std::string saveUnescape(const std::string &s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int hi = hex(s[i + 1]), lo = hex(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += static_cast<char>((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

static bool saveLine(const std::string &line, std::string &key, std::string &value) {
    size_t sp = line.find(' ');
    if (sp == std::string::npos) {
        key = line;
        value.clear();
    } else {
        key = line.substr(0, sp);
        value = line.substr(sp + 1);
    }
    while (!value.empty() && value.back() == '\r') value.pop_back();
    return !key.empty();
}

static int dxOf(int dir) { return dir == 4 ? -1 : dir == 6 ? 1 : 0; }
static int dyOf(int dir) { return dir == 2 ? 1 : dir == 8 ? -1 : 0; }
static int opposite(int dir) { return dir == 2 ? 8 : dir == 8 ? 2 : dir == 4 ? 6 : 4; }

const char *commandName(int code) {
    switch (code) {
    case 0: return "End";
    case 101: return "Show Text";
    case 102: return "Show Choices";
    case 103: return "Input Number";
    case 108: return "Comment";
    case 111: return "Conditional Branch";
    case 112: return "Loop";
    case 113: return "Break Loop";
    case 118: return "Label";
    case 119: return "Jump to Label";
    case 121: return "Control Switches";
    case 122: return "Control Variables";
    case 123: return "Control Self Switch";
    case 129: return "Change Party Member";
    case 134: return "Change Save Access";
    case 135: return "Change Menu Access";
    case 136: return "Change Encounter";
    case 201: return "Transfer Player";
    case 203: return "Set Event Location";
    case 204: return "Scroll Map";
    case 205: return "Set Move Route";
    case 211: return "Change Transparency";
    case 212: return "Show Animation";
    case 213: return "Show Balloon Icon";
    case 214: return "Erase Event";
    case 221: return "Fadeout Screen";
    case 222: return "Fadein Screen";
    case 223: return "Tint Screen";
    case 224: return "Flash Screen";
    case 225: return "Shake Screen";
    case 230: return "Wait";
    case 231: return "Show Picture";
    case 232: return "Move Picture";
    case 233: return "Rotate Picture";
    case 234: return "Tint Picture";
    case 235: return "Erase Picture";
    case 236: return "Set Weather Effects";
    case 241: return "Play BGM";
    case 242: return "Fadeout BGM";
    case 245: return "Play BGS";
    case 246: return "Fadeout BGS";
    case 249: return "Play ME";
    case 250: return "Play SE";
    case 251: return "Stop SE";
    case 322: return "Change Actor Graphic";
    case 352: return "Save Screen";
    case 354: return "Return to Title";
    case 355: return "Script";
    case 655: return "Script Line";
    case 401: return "Text Line";
    case 402: return "When Choice";
    case 403: return "When Cancel";
    case 404: return "End Choices";
    case 408: return "Comment Line";
    case 411: return "Else";
    case 412: return "End Branch";
    case 413: return "End Loop";
    case 505: return "(unused 505)";
    default: return "?";
    }
}

// ---------------------------------------------------------------------------
// Interpreter
// ---------------------------------------------------------------------------

// Ruby 1.8 stores Hash entries in st_table bucket chains. Game_Map builds
// @events and @common_events hashes and iterates them every frame, so the
// update order follows Ruby's table order, not the numeric key order. This
// reproduces st.c (11 initial bins, prime sizes, density 5, prepend chains),
// adapted from Ruby 1.8 st.c and hash.c (Ruby License or BSD-2-Clause).
static std::vector<int> ruby18HashOrder(const std::vector<int> &insertion) {
    static const int primes[] = {11, 19, 37, 67, 131, 283, 521, 1033, 2053, 4099,
                                 8219, 16427, 32771, 65581, 131101, 262147, 524309};
    auto newSize = [&](int size) {
        int newsize = 8;
        for (int i = 0; i < static_cast<int>(sizeof(primes) / sizeof(primes[0])); ++i, newsize <<= 1)
            if (newsize > size) return primes[i];
        return primes[sizeof(primes) / sizeof(primes[0]) - 1];
    };
    int numBins = 11;
    std::vector<std::vector<int>> bins(numBins);
    int entries = 0;
    auto rehash = [&]() {
        int oldBins = numBins;
        numBins = newSize(oldBins + 1);
        std::vector<std::vector<int>> next(numBins);
        for (int b = 0; b < oldBins; ++b) {
            for (int key : bins[b]) {
                uint32_t h = static_cast<uint32_t>(2 * key + 1);
                next[h % static_cast<uint32_t>(numBins)].insert(
                    next[h % static_cast<uint32_t>(numBins)].begin(), key);
            }
        }
        bins = std::move(next);
    };
    for (int key : insertion) {
        if (entries / numBins > 5) rehash();
        uint32_t h = static_cast<uint32_t>(2 * key + 1);
        bins[h % static_cast<uint32_t>(numBins)].insert(
            bins[h % static_cast<uint32_t>(numBins)].begin(), key);
        ++entries;
    }
    std::vector<int> order;
    order.reserve(insertion.size());
    for (const auto &chain : bins)
        for (int key : chain) order.push_back(key);
    return order;
}

void Interpreter::clear() {
    list.clear();
    index = 0;
    eventId = 0;
    originalEventId = 0;
    originalMapId = 0;
    pageIndex = -1;
    waitCount = 0;
    messageWaiting = false;
    running = false;
    movingTarget = -2;
    cantSpeedUp = false;
    cantSpeedDown = false;
    branch.clear();
}

void Interpreter::setup(const std::vector<rpg::EventCommand> &commands, int evId, int dep) {
    clear();
    list = commands;
    eventId = evId;
    mapId = g ? g->mapId : 0;
    originalEventId = evId;
    originalMapId = mapId;
    depth = dep;
    running = true;
}

void Interpreter::setup(std::vector<rpg::EventCommand> &&commands, int evId, int dep) {
    clear();
    list = std::move(commands);
    eventId = evId;
    mapId = g ? g->mapId : 0;
    originalEventId = evId;
    originalMapId = mapId;
    depth = dep;
    running = true;
}

void Interpreter::end() {
    running = false;
    list.clear();
    if (g && eventId > 0) {
        if (RuntimeEvent *ev = g->eventById(eventId)) ev->locked = false;
    }
}

void Interpreter::skip(int indent) {
    // RGSS command_skip: stop on the last command of the indented block.
    // execute() returns true, so update() then lands on the marker after it.
    while (index + 1 < list.size() && list[index + 1].indent > indent) ++index;
}

void Interpreter::jumpToLabel(const std::string &label) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].code == 118 && list[i].s(0) == label) {
            index = i;
            return;
        }
    }
}

void Interpreter::update(bool extraTick) {
    if (!g) return;
    const bool main = (this == &g->mapInterp);
    // Timing patch v8.2: @cantSpeedUp = 1 keeps the event's waits at normal
    // speed during the extra skip ticks (the fast-forward arrow uses this).
    if (extraTick && cantSpeedUp) return;
    if (!running) {
        if (!main) return;
        // Game_Interpreter#update: @list == nil on the map interpreter calls
        // setup_starting_event, so queued events and trigger-1 common events
        // start and run their first command in this same tick.
        if (g->pendingScene != Game::SceneRequest::None || g->transferActive() ||
            g->queuedTransfer)
            return;
        g->setupStartingEvent();
        if (!running) return;
    }
    // RGSS: after a map change the list belongs to no event on the new map.
    if (mapId != g->mapId) eventId = 0;
    if (messageWaiting) {
        // Interactive messages hold the list until the player closes the box.
        if (g->messageOpen()) return;
        messageWaiting = false;
    }
    // Scene_Map#update_scene_change: a queued scene change holds the
    // interpreter until the client opens that scene and clears the request.
    if (g->pendingScene != Game::SceneRequest::None) return;
    // The main map interpreter waits during a transfer, while parallel event
    // interpreters still run inside update_basic's map updates.
    if (main && (g->transferActive() || g->queuedTransfer)) return;
    if (movingTarget != -2) {
        if (g && g->routeForcingAt(movingTarget, movingEventId)) return;
        movingTarget = -2;
    }
    if (waitCount > 0) {
        --waitCount;
        return;
    }
    int guard = 0;
    while (running) {
        if (++guard > 20000) {
            if (g) {
                if (g->sweepIsolated) ++g->commandLimitHits;
                g->message("[interpreter stopped: command limit reached]");
            }
            end();
            return;
        }
        // RGSS ends the list at the last command (the trailing End marker).
        // Code 0 inside a branch is a no-op, not the end of the event.
        if (list.empty() || index + 1 >= list.size()) {
            // RGSS command_end clears @list and update then increments @index
            // once more, so a finished list keeps @index == old list size.
            if (!list.empty()) index = list.size();
            else ++index;
            end();
            // Game_Interpreter#update loops after command_end and calls
            // setup_starting_event. If that refreshes the map and queues an
            // autorun page (or another event was already starting), its
            // commands continue in this same update call.
            if (main) {
                g->setupStartingEvent();
                if (running) continue;
            }
            return;
        }
        if (g && g->sweepIsolated) ++g->commandCounts[list[index].code];
        if (g && g->traceJson) g->traceCommand(list[index], eventId, depth);
        if (g && g->trace) {
            const rpg::EventCommand &c = list[index];
            std::string extra;
            for (size_t k = 0; k < c.parameters.size() && k < 3; ++k) {
                if (auto &p = c.parameters[k]) {
                    if (p->type == Value::INT) extra += " " + std::to_string(p->i);
                    else if (p->type == Value::STR) extra += " \"" + p->s + "\"";
                }
            }
            g->message("[cmd] " + std::to_string(c.code) + " " + commandName(c.code) + extra);
        }
        bool cont = execute();
        if (!cont) return;
        ++index;
    }
}

bool Interpreter::execute() {
    if (!g) return false;
    const rpg::EventCommand &c = list[index];
    const int indent = c.indent;

    switch (c.code) {
    case 101: {   // Show Text, plus following 401 lines
        std::vector<std::string> lines;
        size_t j = index + 1;
        while (j < list.size() && list[j].code == 401) lines.push_back(list[j++].s(0));
        if (this == &g->mapInterp) g->isNotMovable = true;
        if (g->interactive) {
            g->showMessage(lines, c.s(0), c.i(1), c.i(2, 0), c.i(3, 2));
            if (j < list.size() && list[j].code == 103 && lines.size() < 4) {
                // VX setup_num_input: a 103 right after the text (and under
                // four lines) opens the number window when the text finishes;
                // the 103 command is consumed here.
                const rpg::EventCommand &nc = list[j];
                g->messageBox.numberPending = true;
                g->messageBox.numberVarId = nc.i(0, 1);
                g->messageBox.numberDigits = std::max(1, std::min(nc.i(1, 1), 6));
                index = j + 1;
            } else {
                index = j;
            }
            messageWaiting = true;
            return false;
        }
        for (auto &l : lines) g->message(l);
        // A message can be followed directly by choices or number input.
        if (j < list.size() && list[j].code == 102) {
            index = j;
            const rpg::EventCommand &ch = list[index];
            std::vector<std::string> options;
            if (auto arr = ch.v(0); arr && arr->type == Value::ARRAY)
                for (auto &o : arr->items)
                    if (o && o->type == Value::STR) options.push_back(o->s);
            int answer = 0;
            g->choice(options, answer, ch.i(1, 0));
            branch[ch.indent] = answer;
            return true;   // continue at index+1 => the 402 line
        }
        if (j < list.size() && list[j].code == 103) {
            index = j;
            int answer = 0;
            std::vector<std::string> opts;
            g->choice(opts, answer);
            int id = list[index].i(0, 1);
            if (id >= 0 && id < static_cast<int>(g->variables.size())) g->variables[id] = answer;
            return true;
        }
        index = j - 1;
        return true;
    }
    case 102: {   // Show Choices
        std::vector<std::string> options;
        if (auto arr = c.v(0); arr && arr->type == Value::ARRAY)
            for (auto &o : arr->items)
                if (o && o->type == Value::STR) options.push_back(o->s);
        int answer = 0;
        int cancelType = c.i(1, 0);
        if (!g->choose(options, answer, cancelType)) return false;   // waiting for the player
        branch[indent] = answer;
        return true;
    }
    case 103: {   // Input Number
        if (g->interactive) {
            // VX command_103: reopen an empty message window and show the
            // number window at once (used when a 122 or other command sits
            // between the message and the 103). setup_num_input skips ahead.
            g->showNumberInput(c.i(0, 1), c.i(1, 1));
            ++index;
            messageWaiting = true;
            return false;
        }
        int answer = 0;
        if (!g->choose({}, answer)) return false;
        int id = c.i(0, 1);
        if (id >= 0 && id < static_cast<int>(g->variables.size())) g->variables[id] = answer;
        return true;
    }
    case 402:     // When [choice]
        if (branch.count(indent) && branch[indent] == c.i(0)) {
            branch.erase(indent);
            return true;
        }
        skip(indent);
        return true;
    case 403:     // When Cancel
        if (branch.count(indent) && branch[indent] == 4) {
            branch.erase(indent);
            return true;
        }
        skip(indent);
        return true;
    case 404:     // End of choices
        branch.erase(indent);
        return true;
    case 111: {   // Conditional Branch
        bool result = false;
        int kind = c.i(0);
        switch (kind) {
        case 0: {   // switch
            int id = c.i(1);
            bool value = id >= 0 && id < static_cast<int>(g->switches.size()) && g->switches[id];
            result = value == (c.i(2) == 0);
            break;
        }
        case 1: {   // variable
            int id1 = c.i(1);
            long long v1 = (id1 >= 0 && id1 < static_cast<int>(g->variables.size())) ? g->variables[id1] : 0;
            long long v2;
            if (c.i(2) == 0) v2 = c.ll(3);
            else {
                int id2 = c.i(3);
                v2 = (id2 >= 0 && id2 < static_cast<int>(g->variables.size())) ? g->variables[id2] : 0;
            }
            switch (c.i(4)) {
            case 0: result = v1 == v2; break;
            case 1: result = v1 >= v2; break;
            case 2: result = v1 <= v2; break;
            case 3: result = v1 > v2; break;
            case 4: result = v1 < v2; break;
            case 5: result = v1 != v2; break;
            }
            break;
        }
        case 2: {   // self switch (of the event that started this list)
            std::string ch = c.s(1, "A");
            bool value = false;
            if (originalEventId > 0) {
                auto it = g->selfSwitches.find(
                    g->selfKeyOn(originalMapId, originalEventId, ch.empty() ? 'A' : ch[0]));
                if (it != g->selfSwitches.end()) value = it->second;
            }
            result = value == (c.i(2) == 0);
            break;
        }
        case 6: {   // character direction (-1 player, 0 this event, else ID)
            int who = c.i(1);
            int dir = 0;
            bool found = false;
            if (who == -1) {
                dir = g->playerDir;
                found = true;
            } else if (RuntimeEvent *ev = g->eventById(who == 0 ? eventId : who)) {
                dir = ev->dir;
                found = true;
            }
            result = found && dir == c.i(2);
            break;
        }
        case 11:    // button held (Input.press?)
            result = g->buttonHeld(c.i(1));
            break;
        case 12:    // Ruby script condition: the few game flags are evaluated
            result = g->evalScriptCondition(c.s(1));
            break;
        }
        branch[indent] = result ? 1 : 0;
        if (result) {
            branch.erase(indent);
            return true;
        }
        skip(indent);
        return true;
    }
    case 411:     // Else
        if (branch.count(indent) && branch[indent] == 0) {
            branch.erase(indent);
            return true;
        }
        skip(indent);
        return true;
    case 412:     // End Branch
        branch.erase(indent);
        return true;
    case 112:     // Loop
        return true;
    case 413: {   // End Loop: jump back to the matching Loop command
        size_t i = index;
        while (i > 0) {
            --i;
            if (list[i].code == 112 && list[i].indent == indent) {
                index = i;
                return true;
            }
            if (list[i].indent < indent) break;
        }
        return true;
    }
    case 113: {   // Break Loop: skip to the matching End Loop
        int guard = 0;
        size_t i = index + 1;
        while (i < list.size() && guard++ < 100000) {
            if (list[i].code == 413 && list[i].indent < indent) {
                index = i;
                return true;
            }
            ++i;
        }
        return true;
    }
    case 118:     // Label
        return true;
    case 119:     // Jump to Label
        jumpToLabel(c.s(0));
        return true;
    case 134:     // Change Save Access: the Save screen is only opened by events
    case 135:     // Change Menu Access: this game has no menu
        return true;
    case 136:     // Change Encounter (this game has no encounter lists)
        g->consumeEncounterRng();
        return true;
    case 121: {   // Control Switches
        int from = c.i(0), to = c.i(1);
        bool value = c.i(2) == 0;
        for (int i = from; i <= to && i < static_cast<int>(g->switches.size()); ++i)
            if (i >= 0) g->switches[i] = value;
        g->needRefresh = true;
        return true;
    }
    case 122: {   // Control Variables
        int from = c.i(0), to = c.i(1), op = c.i(2), operand = c.i(3);
        long long value = 0;
        switch (operand) {
        case 0: value = c.ll(4); break;
        case 1: {
            int id = c.i(4);
            value = (id >= 0 && id < static_cast<int>(g->variables.size())) ? g->variables[id] : 0;
            break;
        }
        case 2: {
            int lo = c.i(4), hi = c.i(5);
            if (hi < lo) std::swap(lo, hi);
            value = hi >= lo ? lo + rubyRandInt(hi - lo + 1) : lo;
            break;
        }
        case 6: {   // character position (-1 player, 0 this event, else ID)
            int who = c.i(4);
            int what = c.i(5);
            // Game_Map#adjust_x/adjust_y and Game_Character#screen_x/screen_y:
            // real positions are in 1/256 tile units, the display offsets
            // are in the same units, and one tile is 32 pixels.
            auto floorDiv8 = [](long long v) -> long long {
                return v >= 0 ? v / 8 : -((-v + 7) / 8);
            };
            auto adjustX = [&](int realX) -> long long {
                if (g->map && (g->map->scrollType == 2 || g->map->scrollType == 3)) {
                    int margin = (g->map->width - 17) * 256 / 2;
                    if (realX < g->displayX - margin)
                        return static_cast<long long>(realX) - g->displayX + g->map->width * 256;
                }
                return static_cast<long long>(realX) - g->displayX;
            };
            auto adjustY = [&](int realY) -> long long {
                if (g->map && (g->map->scrollType == 1 || g->map->scrollType == 3)) {
                    int margin = (g->map->height - 13) * 256 / 2;
                    if (realY < g->displayY - margin)
                        return static_cast<long long>(realY) - g->displayY + g->map->height * 256;
                }
                return static_cast<long long>(realY) - g->displayY;
            };
            auto screenX = [&](int realX) -> long long {
                return floorDiv8(adjustX(realX) + 8007) - 1000 + 16;
            };
            auto screenY = [&](int realY, const MoveState &mv, bool object) -> long long {
                long long y = floorDiv8(adjustY(realY) + 8007) - 1000 + 32;
                if (!object) y -= 4;   // non-object characters stand 4 px higher
                int n = mv.jumpCount >= mv.jumpPeak ? mv.jumpCount - mv.jumpPeak
                                                     : mv.jumpPeak - mv.jumpCount;
                y -= (1LL * mv.jumpPeak * mv.jumpPeak - 1LL * n * n) / 2;
                return y;
            };
            auto pick = [&](int x, int y, int dir, const MoveState &mv, bool object) -> long long {
                switch (what) {
                case 0: return x;
                case 1: return y;
                case 2: return dir;
                case 3: return screenX(mv.realX);
                case 4: return screenY(mv.realY, mv, object);
                default: return 0;
                }
            };
            if (who == -1) {
                value = pick(g->playerX, g->playerY, g->playerDir, g->playerMv, false);
            } else if (RuntimeEvent *ev = g->eventById(who == 0 ? eventId : who)) {
                bool object = ev->tileId > 0 ||
                              (ev->page && !ev->page->characterName.empty() &&
                               ev->page->characterName[0] == '!');
                value = pick(ev->x, ev->y, ev->dir, ev->mv, object);
            }
            break;
        }
        case 7: {   // other
            switch (c.i(4)) {
            case 0: value = g->mapId; break;                 // map ID
            case 1: value = static_cast<long long>(g->party.size()); break;   // party members
            case 2: value = g->gold; break;                  // gold
            case 3: value = g->steps; break;                 // steps
            case 4: value = g->frameCount / 60; break;       // play time (seconds)
            case 5: value = 0; break;                        // timer (not used)
            case 6: value = g->saveCount; break;             // save count
            default: value = 0; break;
            }
            break;
        }
        }
        for (int i = from; i <= to && i < static_cast<int>(g->variables.size()); ++i) {
            if (i < 0) continue;
            switch (op) {
            case 0: g->variables[i] = value; break;
            case 1: g->variables[i] += value; break;
            case 2: g->variables[i] -= value; break;
            case 3: g->variables[i] *= value; break;
            case 4: if (value) g->variables[i] /= value; break;
            case 5:
                if (value) {
                    long long r = g->variables[i] % value;
                    if (r != 0 && ((r < 0) != (value < 0))) r += value;
                    g->variables[i] = r;
                }
                break;
            }
            g->variables[i] = std::max(-99999999LL, std::min(99999999LL, g->variables[i]));
        }
        g->needRefresh = true;
        return true;
    }
    case 123: {   // Control Self Switch
        // RGSS uses @map_id and @original_event_id here, so a self switch
        // after a Transfer Player still belongs to the event that started the
        // list (for example, the door that closes itself behind the player).
        if (originalEventId > 0) {
            std::string ch = c.s(0, "A");
            g->selfSwitches[g->selfKeyOn(originalMapId, originalEventId, ch.empty() ? 'A' : ch[0])] =
                (c.i(1) == 0);
        }
        g->needRefresh = true;
        return true;
    }
    case 129: {   // Change Party Member
        int id = c.i(0);
        if (c.i(1) == 0) {
            if (std::find(g->party.begin(), g->party.end(), id) == g->party.end() && g->party.size() < 4)
                g->party.push_back(id);
        } else {
            g->party.erase(std::remove(g->party.begin(), g->party.end(), id), g->party.end());
        }
        g->needRefresh = true;
        return true;
    }
    case 201: {   // Transfer Player
        if (g->messageOpen()) return false;
        // Game_Player#transfer?: a pending transfer (before the map switch)
        // makes the command wait without advancing. A transfer requested
        // during the fade-in is queued for after the current transfer.
        if (g->queuedTransfer || (g->transferActive() && g->transferNeedsSwitch))
            return false;
        g->isSpeeded = false;
        g->isAllRight = 0;
        g->transferMap = c.i(1);
        g->transferX = c.i(2);
        g->transferY = c.i(3);
        g->transferDir = c.i(4, 2);
        if (!g->transferActive()) g->beginTransfer();
        else g->queuedTransfer = true;
        ++index;
        return false;
    }
    case 203: {   // Set Event Location (-1 player, 0 this event, else ID)
        int who = c.i(0);
        RuntimeEvent *ev = who == -1 ? nullptr : g->eventById(who == 0 ? eventId : who);
        if (who != -1 && !ev) return true;
        if (who == -1) {
            int x = g->playerX, y = g->playerY;
            if (c.i(1) == 0) { x = c.i(2); y = c.i(3); }
            else if (c.i(1) == 1) {
                auto var = [&](int k) {
                    int vid = c.i(k);
                    return (vid >= 0 && vid < static_cast<int>(g->variables.size())) ? static_cast<int>(g->variables[vid]) : 0;
                };
                x = var(2);
                y = var(3);
            }
            g->placePlayer(x, y, c.i(4));
        } else {
            int x = ev->x, y = ev->y;
            if (c.i(1) == 0) { x = c.i(2); y = c.i(3); }
            else if (c.i(1) == 1) {
                auto var = [&](int k) {
                    int vid = c.i(k);
                    return (vid >= 0 && vid < static_cast<int>(g->variables.size())) ? static_cast<int>(g->variables[vid]) : 0;
                };
                x = var(2);
                y = var(3);
            } else if (c.i(1) == 2) {   // swap with another character
                int other = c.i(2);
                RuntimeEvent *ev2 = nullptr;
                int ox = 0, oy = 0;
                if (other == -1) { ox = g->playerX; oy = g->playerY; }
                else if ((ev2 = g->eventById(other == 0 ? eventId : other)) != nullptr) { ox = ev2->x; oy = ev2->y; }
                if (other != -1 && !ev2) {
                    // The other character is missing: nothing moves.
                } else {
                    // Game_Character#moveto calls straighten: it resets the
                    // animation count and sets pattern 1 when animation is on.
                    auto movetoEvent = [](RuntimeEvent &target, int tx, int ty) {
                        target.x = tx;
                        target.y = ty;
                        target.mv.realX = tx * 256;
                        target.mv.realY = ty * 256;
                        if (target.mv.walkAnime || target.mv.stepAnime) target.mv.pattern = 1;
                        target.mv.animeCount = 0;
                    };
                    movetoEvent(*ev, ox, oy);
                    if (other == -1) {
                        // The original moves the player without turning it; the
                        // facing parameter applies to the event only.
                        g->placePlayer(x, y, 0);
                    } else {
                        movetoEvent(*ev2, x, y);
                    }
                }
                int dir = c.i(4);
                if (dir >= 2 && !ev->mv.directionFix) {
                    ev->dir = dir;
                    ev->mv.stopCount = 0;
                }
                g->rebuildEventIndex();
                return true;
            }
            ev->x = x;
            ev->y = y;
            ev->mv.realX = x * 256;
            ev->mv.realY = y * 256;
            if (ev->mv.walkAnime || ev->mv.stepAnime) ev->mv.pattern = 1;
            ev->mv.animeCount = 0;
            int dir = c.i(4);
            if (dir >= 2 && !ev->mv.directionFix) {
                ev->dir = dir;
                ev->mv.stopCount = 0;
            }
            g->rebuildEventIndex();
        }
        return true;
    }
    case 204: {   // Scroll Map [direction, distance, speed]
        // RGSS waits while the previous scroll is still running.
        if (g->scrolling()) return false;
        g->startScroll(c.i(0), c.i(1), c.i(2));
        return true;
    }
    case 221: {   // Fadeout Screen: always 30 frames, no parameters
        if (g->messageOpen()) return false;
        if (this == &g->mapInterp) g->fadeIOEventId = eventId;
        g->startFade(0, 30);
        waitCount = 29;
        ++index;
        return false;
    }
    case 222: {   // Fadein Screen: always 30 frames, no parameters
        if (g->messageOpen()) return false;
        if (this == &g->mapInterp) g->fadeIOEventId = eventId;
        g->startFade(255, 30);
        waitCount = 29;
        ++index;
        return false;
    }
    case 223: {   // Tint Screen
        Game::ScreenTone target;
        double t[4];
        if (readColorTone(c.v(0), t)) {
            target.r = t[0]; target.g = t[1]; target.b = t[2]; target.gray = t[3];
        }
        int frames = c.i(1);
        bool wait = c.i(2) != 0;
        g->startTint(target, frames);
        if (wait && frames > 0) {
            waitCount = frames - 1;
            ++index;
            return false;
        }
        return true;
    }
    case 224: {   // Flash Screen
        double t[4] = {255, 255, 255, 0};
        readColorTone(c.v(0), t);
        int frames = c.i(1);
        bool wait = c.i(2) != 0;
        int r = static_cast<int>(t[0]), gg = static_cast<int>(t[1]), b = static_cast<int>(t[2]);
        int a = static_cast<int>(t[3]);
        g->startFlash(r, gg, b, a, frames);
        if (wait && frames > 0) {
            waitCount = frames - 1;
            ++index;
            return false;
        }
        return true;
    }
    case 225: {   // Shake Screen
        int power = c.i(0), speed = c.i(1), frames = c.i(2);
        bool wait = c.i(3) != 0;
        g->startShake(power, speed, frames);
        if (wait && frames > 0) {
            waitCount = frames - 1;
            ++index;
            return false;
        }
        return true;
    }
    case 236: {   // Set Weather Effects [type, power, duration, wait]
        g->screenWeather(c.i(0), c.i(1), c.i(2));
        // Weather stays until it is changed again; duration is only the
        // change time and the optional wait time.
        bool wait = c.i(3) != 0;
        int frames = c.i(2);
        if (wait && frames > 0) {
            waitCount = frames - 1;
            ++index;
            return false;
        }
        return true;
    }
    case 205: {   // Set Move Route
        int target = c.i(0);
        VPtr routeVal = c.v(1);
        if (routeVal && routeVal->type == Value::OBJECT) {
            rpg::MoveRoute route;
            route.repeat = ivBool(routeVal, "@repeat");
            route.wait = ivBool(routeVal, "@wait");
            route.skippable = ivBool(routeVal, "@skippable");
            for (const VPtr &e : ivArr(routeVal, "@list")) {
                if (!e) continue;
                rpg::MoveCommand mc;
                mc.code = ivInt(e, "@code");
                if (VPtr p = ivGet(e, "@parameters"); p && p->type == Value::ARRAY) mc.parameters = p->items;
                route.list.push_back(std::move(mc));
            }
            if (this == &g->mapInterp && route.wait) g->isNotMovable = true;
            g->forceMoveRoute(target, eventId, route);
            if (route.wait && g->routeForcingAt(target, eventId)) {
                movingTarget = target;
                movingEventId = eventId;
                ++index;
                return false;
            }
        }
        return true;
    }
    case 211:     // Change Transparency
        g->playerMv.transparent = c.i(0) == 0;
        return true;
    case 214: {   // Erase Event
        if (RuntimeEvent *ev = g->eventById(eventId)) ev->erased = true;
        return true;
    }
    case 230: {   // Wait: stop the list for N frames (RGSS @wait_count)
        if (this == &g->mapInterp) g->isNotMovable = true;
        int frames = c.i(0);
        if (frames <= 0) return true;
        waitCount = frames - 1;
        ++index;   // the wait is done; resume at the next command
        return false;
    }
    case 352: {   // Save Screen. The custom Timing script erases the helper
                  // pictures ($picNumSpeed = 8, $picNumSkip = 10) first.
        g->pictures.erase(8);
        g->pictures.erase(10);
        g->pendingScene = Game::SceneRequest::Save;
        ++index;
        return false;
    }
    case 354: {   // Return to Title (Timing: may trigger the title easter egg)
        long long chance = (Game::kTitleEggVariable < static_cast<int>(g->variables.size()))
                               ? g->variables[Game::kTitleEggVariable] : 0;
        if (!g->noTitleEasterEgg && rubyRandInt(100) < chance) {
            if (Game::kTitleEggSwitch < static_cast<int>(g->switches.size()))
                g->switches[Game::kTitleEggSwitch] = true;
            cantSpeedUp = true;
            cantSpeedDown = true;
            // Timing sets @wait_count = 40 and returns true: update() then
            // advances and consumes one wait step on the same frame, so the
            // next command runs 40 frames later (like Wait 40).
            waitCount = 39;
            ++index;
            g->noTitleEasterEgg = true;
            return false;
        }
        g->returnedToTitle = true;
        g->quit = true;
        g->isSpeeded = false;
        g->isAllRight = 0;
        end();
        return false;
    }
    case 355: {   // Script
        std::string code = c.s(0) + "\n";
        size_t j = index + 1;
        while (j < list.size() && list[j].code == 655) code += list[j++].s(0) + "\n";
        index = j - 1;
        g->script(code, this);
        return true;
    }
    case 212: {   // Show Animation (-1 player, 0 this event, else ID)
        int who = c.i(0), anim = c.i(1);
        if (who == -1) {
            g->playerAnimationId = anim;
        } else if (RuntimeEvent *ev = g->eventById(who == 0 ? eventId : who)) {
            ev->animationId = anim;
        }
        return true;
    }
    case 213: {   // Show Balloon Icon (-1 player, 0 this event, else ID)
        int who = c.i(0), balloon = c.i(1);
        if (who == -1) {
            g->playerBalloonId = balloon;
            g->playerBalloonTimer = 0;
        } else if (RuntimeEvent *ev = g->eventById(who == 0 ? eventId : who)) {
            ev->balloonId = balloon;
            ev->balloonTimer = 0;
        }
        return true;
    }
    case 231: {   // Show Picture
        int number = c.i(0);
        std::string name = c.s(1);
        // The renderer decodes the picture on demand and frees the pixels
        // after the texture upload, so do not preload it here.
        Game::PictureState &p = g->pictures[number];
        p = Game::PictureState{};
        p.number = number;
        p.name = name;
        p.origin = c.i(2);
        int designation = c.i(3);
        auto var = [&](int id) -> int {
            return (id >= 0 && id < static_cast<int>(g->variables.size())) ? static_cast<int>(g->variables[id]) : 0;
        };
        p.x = designation == 1 ? var(c.i(4)) : c.i(4);
        p.y = designation == 1 ? var(c.i(5)) : c.i(5);
        p.zoomX = c.i(6, 100);
        p.zoomY = c.i(7, 100);
        p.opacity = c.i(8, 255);
        p.blend = c.i(9);
        p.targetX = p.x;
        p.targetY = p.y;
        p.targetZoomX = p.zoomX;
        p.targetZoomY = p.zoomY;
        p.targetOpacity = p.opacity;
        return true;
    }
    case 232: {   // Move Picture
        int number = c.i(0);
        auto it = g->pictures.find(number);
        if (it == g->pictures.end()) return true;
        Game::PictureState &p = it->second;
        int designation = c.i(3);
        auto var = [&](int id) -> int {
            return (id >= 0 && id < static_cast<int>(g->variables.size())) ? static_cast<int>(g->variables[id]) : 0;
        };
        p.origin = c.i(2);
        p.targetX = designation == 1 ? var(c.i(4)) : c.i(4);
        p.targetY = designation == 1 ? var(c.i(5)) : c.i(5);
        p.targetZoomX = c.i(6, 100);
        p.targetZoomY = c.i(7, 100);
        p.targetOpacity = c.i(8, 255);
        p.blend = c.i(9);
        int frames = c.i(10);
        p.moveFrames = std::max(0, frames);
        if (frames <= 0) {
            p.x = p.targetX; p.y = p.targetY;
            p.zoomX = p.targetZoomX; p.zoomY = p.targetZoomY;
            p.opacity = p.targetOpacity;
        } else if (c.i(11) != 0) {
            waitCount = frames - 1;
            ++index;
            return false;
        }
        return true;
    }
    case 233:     // Rotate Picture: set the speed; update() turns it each frame
        if (auto it = g->pictures.find(c.i(0)); it != g->pictures.end())
            it->second.rotateSpeed = c.i(1);
        return true;
    case 234: {   // Tint Picture
        auto it = g->pictures.find(c.i(0));
        double t[4];
        int frames = c.i(2);
        if (it != g->pictures.end() && readColorTone(c.v(1), t)) {
            Game::PictureState &p = it->second;
            p.toneTarget = {t[0], t[1], t[2], t[3]};
            p.toneFrames = std::max(0, frames);
            if (p.toneFrames == 0) p.tone = p.toneTarget;
        }
        bool wait = c.i(3) != 0;
        if (wait && frames > 0) {
            waitCount = frames - 1;
            ++index;
            return false;
        }
        return true;
    }
    case 235:     // Erase Picture
        g->pictures.erase(c.i(0));
        return true;
    case 241: {   // Play BGM
        rpg::AudioRef a = c.audio(0);
        g->playSound("BGM", a, true);
        return true;
    }
    case 242: {   // Fadeout BGM (seconds, like RPG::BGM.fade(time * 1000))
        g->fadeSound("BGM", c.i(0) * 1000);
        return true;
    }
    case 245: {   // Play BGS
        rpg::AudioRef a = c.audio(0);
        g->playSound("BGS", a, true);
        return true;
    }
    case 246: {   // Fadeout BGS (seconds)
        g->fadeSound("BGS", c.i(0) * 1000);
        return true;
    }
    case 249: {   // Play ME
        rpg::AudioRef a = c.audio(0);
        g->playSound("ME", a, false);
        return true;
    }
    case 250: {   // Play SE
        rpg::AudioRef a = c.audio(0);
        g->playSound("SE", a, false);
        return true;
    }
    case 251:     // Stop SE
        g->stopSound("SE");
        return true;
    case 322: {   // Change Actor Graphic
        int actorId = c.i(0);
        if (actorId > 0 && actorId < static_cast<int>(g->db.actors.size())) {
            rpg::Actor &a = g->db.actors[actorId];
            a.characterName = c.s(1);
            a.characterIndex = c.i(2);
            a.faceName = c.s(3);
            a.faceIndex = c.i(4);
        }
        // Game_Interpreter#command_322 always calls $game_player.refresh, which
        // copies the party leader's sheet over the player. That also replaces
        // a sheet set by a move route (command 41), as the original does.
        g->playerMv.hasGraphic = false;
        return true;
    }
    default:
        // Graphics, audio, pictures, weather, battle and unknown commands:
        // accepted and ignored, like the original interpreter does for
        // commands that only touch the screen.
        return true;
    }
}

// ---------------------------------------------------------------------------
// Game
// ---------------------------------------------------------------------------
bool Game::load(const std::string &dir, std::string &error) {
    if (!db.load(dir, error)) return false;
    defaultActors = db.actors;
    dataDir = dir;
    if (saveDir.empty()) {
        // The original game runs from the folder above Data/ and keeps saves
        // in Saves/. When the data files sit directly in the given folder,
        // use a Saves/ folder next to them.
        std::string base = dir;
        size_t slash = base.find_last_of("/\\");
        if (slash != std::string::npos) base = base.substr(slash + 1);
        std::string lower = base;
        for (char &ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (lower == "data" && slash != std::string::npos)
            saveDir = dir.substr(0, slash) + "/Saves";
        else
            saveDir = dir + "/Saves";
    }
    assets.setDirs(dir, assetDir);
    switches.assign(std::max<size_t>(1, db.system.switchNames.size()), false);
    variables.assign(std::max<size_t>(1, db.system.variableNames.size()), 0);
    if (switches.size() < 1001) switches.resize(1001, false);
    if (variables.size() < 1001) variables.resize(1001, 0);
    mapInterp.g = this;
    loadAchievements();
    loadTranslation();
    return true;
}

// RGSS2 RPG::BGM/BGS#play: a call with an empty name stops the channel and
// clears the saved track. Game_Map#autoplay calls play unconditionally on
// maps that set autoplay_bgs, and many maps leave the name empty to end the
// previous map's loop (for example the balcony wind when entering the hall).
void Game::playSound(const std::string &folder, const rpg::AudioRef &ref, bool loop) {
    if (ref.name.empty()) {
        if (folder == "BGM") {
            stopSound("BGM");
            bgmVolume = ref.volume;
            bgmPitch = ref.pitch;
        } else if (folder == "BGS") {
            stopSound("BGS");
            bgsVolume = ref.volume;
            bgsPitch = ref.pitch;
        }
        return;
    }
    if (folder == "BGM" || folder == "BGS") {
        const bool isBgm = folder == "BGM";
        const std::string &current = isBgm ? currentBgm : currentBgs;
        const int fadeFrames = isBgm ? bgmFadeFrames : bgsFadeFrames;
        // RGSS2: playing the track that is already playing continues from
        // where it is instead of starting over. Game_Map#autoplay calls play
        // on every map transfer, so maps that share a BGM keep it running.
        // A volume or pitch change adjusts the running track; a fade or a
        // stopped channel plays it again from the start.
        if (!current.empty() && current == ref.name && fadeFrames == 0 && soundSink &&
            soundSink->playing(folder)) {
            if (isBgm) {
                bgmVolume = ref.volume;
                bgmPitch = ref.pitch;
            } else {
                bgsVolume = ref.volume;
                bgsPitch = ref.pitch;
            }
            soundSink->setVolume(folder,
                                 static_cast<float>(std::max(0, std::min(ref.volume, 100))) / 100.0f);
            soundSink->setPitch(folder,
                                static_cast<float>(std::max(50, std::min(ref.pitch, 150))) / 100.0f);
            return;
        }
    }
    if (folder == "BGM") {
        currentBgm = ref.name;
        bgmPausedForMe = false;
        bgmVolume = ref.volume;
        bgmPitch = ref.pitch;
        bgmFadeFrames = bgmFadeTotal = 0;
    } else if (folder == "BGS") {
        currentBgs = ref.name;
        bgsVolume = ref.volume;
        bgsPitch = ref.pitch;
        bgsFadeFrames = bgsFadeTotal = 0;
    }
    if (!soundSink) return;
    soundSink->play(folder, ref, loop);
    // Like the original player: a ME pauses the BGM. updateSounds() resumes it
    // when the ME has played to its end.
    if (folder == "ME" && !currentBgm.empty() && soundSink->playing("BGM")) {
        soundSink->setPaused("BGM", true);
        bgmPausedForMe = true;
    }
}

// RPG::BGM.stop / RPG::BGS.stop: stop the channel and clear the saved track
// (RGSS2 sets @@last = BGM.new / BGS.new).
void Game::stopSound(const std::string &folder) {
    if (folder == "BGM") {
        bgmPausedForMe = false;
        bgmFadeFrames = bgmFadeTotal = 0;
        currentBgm.clear();
    } else if (folder == "BGS") {
        bgsFadeFrames = bgsFadeTotal = 0;
        currentBgs.clear();
    }
    if (soundSink) soundSink->stop(folder);
}

// RPG::BGM.fade / RPG::BGS.fade: fade from the current volume to zero over
// `ms` milliseconds at 60 frames per second, then stop the channel. RGSS2
// also clears the saved track (the intro river fade must not stay in a save).
void Game::fadeSound(const std::string &folder, int ms) {
    int frames = (std::max(0, ms) * 60 + 999) / 1000;
    if (folder == "BGM") {
        currentBgm.clear();
        if (frames <= 0) {
            stopSound("BGM");
            return;
        }
        bgmFadeFrames = bgmFadeTotal = frames;
    } else if (folder == "BGS") {
        currentBgs.clear();
        if (frames <= 0) {
            stopSound("BGS");
            return;
        }
        bgsFadeFrames = bgsFadeTotal = frames;
    }
}

void Game::updateSoundFades() {
    if (!soundSink) {
        bgmFadeFrames = bgsFadeFrames = 0;
        return;
    }
    auto step = [&](const std::string &folder, int &frames, int &total, int baseVolume,
                    bool pausedForMe) {
        if (frames <= 0) return;
        --frames;
        if (frames <= 0) {
            frames = total = 0;
            if (pausedForMe) soundSink->setPaused(folder, false);
            soundSink->stop(folder);
            if (folder == "BGM") bgmPausedForMe = false;
            return;
        }
        float volume = static_cast<float>(std::max(0, baseVolume)) / 100.0f *
                       static_cast<float>(frames) / static_cast<float>(std::max(1, total));
        soundSink->setVolume(folder, volume);
    };
    step("BGM", bgmFadeFrames, bgmFadeTotal, bgmVolume, bgmPausedForMe);
    step("BGS", bgsFadeFrames, bgsFadeTotal, bgsVolume, false);
}

void Game::updateSounds() {
    updateSoundFades();
    if (!soundSink || !bgmPausedForMe) return;
    if (soundSink->playing("ME")) return;
    bgmPausedForMe = false;
    soundSink->setPaused("BGM", false);
}

void Game::newGame() {
    seedRubyRandom(randomSeed);
    std::fill(switches.begin(), switches.end(), false);
    std::fill(variables.begin(), variables.end(), 0);
    selfSwitches.clear();
    gold = 0;
    steps = 0;
    frameCount = 0;
    pendingScene = SceneRequest::None;
    db.actors = defaultActors;
    if (playerName.empty()) playerName = "Colin";
    if (db.actors.size() > 1) db.actors[1].name = playerName;
    party = db.system.partyMembers;
    playerMv = MoveState{};
    playerThrough = false;
    playerDir = 2;
    playerMv.moveSpeed = 4;
    // A new game starts with fresh screen state, like a new Scene_Map.
    messageBox = MessageState{};
    choiceBox = ChoiceState{};
    numberInput = NumberInputState{};
    animations.clear();
    playerAnimationId = 0;
    parallaxX = parallaxY = 0;
    pictures.clear();
    fade = 255.0;
    fadeOutFrames = fadeInFrames = 0;
    tone = ScreenTone{};
    toneTarget = ScreenTone{};
    toneFrames = 0;
    flashA = 0;
    flashFrames = 0;
    shake = 0.0;
    shakeFrames = 0;
    weatherType = 0;
    weatherPower = 0;
    weatherTypeTarget = weatherDuration = 0;
    weatherMax = weatherMaxTarget = 0.0;
    resetWeatherSprites();
    playerBalloonId = 0;
    playerBalloonTimer = 0;
    transferPhase = 0;
    transferNeedsSwitch = false;
    queuedTransfer = false;
    graphicsBrightness = 255.0;
    displayX = displayY = 0;
    scrollDir = 0;
    scrollRest = 0;
    scrollSpeed = 0;
    resetTimingState();
    saveCount = 0;
    noTitleEasterEgg = false;
    quit = false;
    returnedToTitle = false;
    setupMap(db.system.startMapId);
    placePlayer(db.system.startX, db.system.startY, 2);
    resetWeatherSprites();
    updateWeatherSprites();
}

void Game::placePlayer(int x, int y, int dir, bool rollEncounter) {
    playerX = x;
    playerY = y;
    if (dir >= 2) playerDir = dir;
    playerMv.realX = x * 256;
    playerMv.realY = y * 256;
    playerMv.pattern = playerMv.originalPattern;
    playerMv.stopCount = 0;
    playerMv.jumpCount = 0;
    playerMv.animeCount = 0;
    centerCamera();
    // Game_Player#moveto rolls a new encounter count. Loading a save only
    // calls $game_player.center on version mismatch (or keeps the saved
    // position when the version matches), so it must not consume random
    // numbers before the first frame.
    if (rollEncounter) consumeEncounterRng();
}

bool Game::playerMoving() const {
    return playerMv.jumpCount > 0 || playerMv.realX != playerX * 256 ||
           playerMv.realY != playerY * 256;
}

bool Game::eventMoving(const RuntimeEvent &ev) const {
    return ev.mv.jumpCount > 0 || ev.mv.realX != ev.x * 256 || ev.mv.realY != ev.y * 256;
}

std::string Game::selfKey(int eventId, char ch) const {
    return selfKeyOn(mapId, eventId, ch);
}

std::string Game::selfKeyOn(int map, int eventId, char ch) const {
    // Key format: "map/event/A"
    return std::to_string(map) + "/" + std::to_string(eventId) + "/" + ch;
}

const rpg::EventPage *Game::activePage(const rpg::EventData &data) {
    return activePageOn(data, mapId);
}

const rpg::EventPage *Game::activePageOn(const rpg::EventData &data, int map) {
    for (auto it = data.pages.rbegin(); it != data.pages.rend(); ++it) {
        const rpg::EventPage &p = *it;
        const rpg::PageCondition &cnd = p.condition;
        if (cnd.switch1Valid && !(cnd.switch1Id < static_cast<int>(switches.size()) && switches[cnd.switch1Id]))
            continue;
        if (cnd.switch2Valid && !(cnd.switch2Id < static_cast<int>(switches.size()) && switches[cnd.switch2Id]))
            continue;
        if (cnd.variableValid) {
            long long v = cnd.variableId < static_cast<int>(variables.size()) ? variables[cnd.variableId] : 0;
            if (v < cnd.variableValue) continue;
        }
        if (cnd.selfSwitchValid) {
            auto it2 = selfSwitches.find(selfKeyOn(map, data.id, cnd.selfSwitchCh));
            if (it2 == selfSwitches.end() || !it2->second) continue;
        }
        return &p;
    }
    return nullptr;
}

// Resumes an event's active page after a save. The port's .csave format has
// no full interpreter list, so it stores the event and command index and the
// list is taken from the same map data. The original save keeps the list
// itself; loadRvdataSave restores that directly.
bool Game::resumeEventInterpreter(int originalEventId, int originalMapId, int eventId, int savedIndex,
                                  int savedWait, int savedPage, int savedTrigger) {
    const rpg::MapData *m = db.map(originalMapId);
    if (!m) return false;
    auto it = m->events.find(originalEventId);
    if (it == m->events.end()) return false;
    // Prefer the page that was running when the save was made: a save prompt
    // can follow a self-switch or switch change that already selects a higher
    // page, and the event must continue its old page's list. Older .csave
    // files have no page index, so pick the page whose list can hold the saved
    // command index and whose trigger and conditions match the saved event.
    int pageIdx = -1;
    const rpg::EventPage *page = nullptr;
    const auto &pages = it->second.pages;
    const rpg::EventPage *active = activePageOn(it->second, originalMapId);
    auto listFits = [&](const rpg::EventPage &p) {
        return p.list.size() > 1 && static_cast<int>(p.list.size()) > savedIndex;
    };
    if (savedPage >= 0 && savedPage < static_cast<int>(pages.size())) {
        pageIdx = savedPage;
        page = &pages[savedPage];
    } else {
        int bestScore = -1000000;
        for (size_t i = 0; i < pages.size(); ++i) {
            const rpg::EventPage &p = pages[i];
            if (!listFits(p)) continue;
            int score = 0;
            if (savedTrigger >= 0) score += p.trigger == savedTrigger ? 4 : -2;
            if (&p == active) score += 2;
            if (p.trigger >= 1 && p.trigger <= 3) score += 1;
            if (score > bestScore) {
                bestScore = score;
                pageIdx = static_cast<int>(i);
                page = &p;
            }
        }
        if (!page) {
            // No list can hold the saved index: keep the active page and clamp,
            // else run the longest page that has commands at all.
            if (active && active->list.size() > 1) {
                page = active;
            } else {
                for (size_t i = 0; i < pages.size(); ++i)
                    if (pages[i].list.size() > 1 &&
                        (!page || pages[i].list.size() > page->list.size()))
                        page = &pages[i];
            }
            if (page)
                for (size_t i = 0; i < pages.size(); ++i)
                    if (&pages[i] == page) pageIdx = static_cast<int>(i);
        }
    }
    if (!page || page->list.size() <= 1) return false;
    mapInterp.clear();
    mapInterp.g = this;
    mapInterp.list = page->list;
    mapInterp.eventId = eventId > 0 ? eventId : originalEventId;
    mapInterp.mapId = originalMapId;
    mapInterp.originalEventId = originalEventId;
    mapInterp.originalMapId = originalMapId;
    mapInterp.pageIndex = pageIdx;
    int last = static_cast<int>(mapInterp.list.size()) - 1;
    mapInterp.index = static_cast<size_t>(std::max(0, std::min(savedIndex, last)));
    mapInterp.waitCount = std::max(0, savedWait);
    mapInterp.running = true;
    if (originalMapId != mapId) {
        // Resume is running a page from another map. Keep a copy of its list
        // before the extra map is released; the current map stays cached.
        mapInterp.list.detach();
        db.releaseMapsExcept(mapId);
    }
    if (RuntimeEvent *ev = eventById(mapInterp.eventId); ev && ev->trigger < 3) ev->locked = true;
    return true;
}

// Reads the graphics and audio a map needs from the player's game copy.
// Missing files are remembered by the loader, so this stays cheap.
void Game::loadMapAssets(const rpg::MapData &data) {
    // Graphics are decoded on demand by the renderer and released after the
    // texture takes a copy, so loading a map does not preload sheets here.
    // Game_Map#autoplay plays the map's BGM/BGS even when the name is empty:
    // an empty name stops the channel and clears the saved track.
    if (data.autoplayBgm) playSound("BGM", data.bgm, true);
    if (data.autoplayBgs) playSound("BGS", data.bgs, true);
}

void Game::setupMap(int id) {
    mapInterp.clear();
    mapInterp.g = this;
    parallelCommon.clear();
    events.clear();
    map = nullptr;
    eventBuckets_.clear();
    eventIndexById_.clear();
    // VX replaces @map on every map change and lets Ruby free the old map.
    // Free cached maps first so loading the new map does not need memory for
    // both maps at once (a transfer detaches its running command list first).
    db.releaseMapsExcept(id);
    const rpg::MapData *m = db.map(id);
    ++spritesetGeneration;
    map = m;
    mapId = id;
    displayX = displayY = 0;
    parallaxX = parallaxY = 0;
    animations.clear();
    playerAnimationId = 0;
    numberInput = NumberInputState{};
    scrollDir = 0;
    scrollRest = 0;
    scrollSpeed = 0;
    traceMap();
    if (!m) {
        message("[map " + std::to_string(id) + " is missing]");
        return;
    }
    // Game_Map#setup_events builds @events in @map.events.keys order. Ruby 1.8
    // Marshal.load and the fresh @events hash each reorder integer keys, so
    // reproduce those two Hash passes over the map file's key order.
    std::vector<int> eventIds = m->eventOrder;
    if (eventIds.empty())
        for (const auto &kv : m->events) eventIds.push_back(kv.first);
    std::vector<int> eventOrder = ruby18HashOrder(ruby18HashOrder(eventIds));
    for (int eid : eventOrder) {
        auto it = m->events.find(eid);
        if (it == m->events.end()) continue;
        RuntimeEvent ev;
        ev.data = &it->second;
        ev.x = it->second.x;
        ev.y = it->second.y;
        ev.dir = 2;
        ev.mv.realX = ev.x * 256;
        ev.mv.realY = ev.y * 256;
        events.push_back(std::move(ev));
    }
    rebuildEventIndex();
    loadMapAssets(*m);
    needRefresh = true;
    // Game_Map#setup_events creates Game_CommonEvent objects (which call
    // refresh), then Scene_Map#start calls $game_map.refresh. refreshEvents
    // also refreshes the common events and their cached active flags.
    refreshEvents();
    commonEventOrder.clear();
    std::vector<int> commonIds;
    for (int i = 1; i < static_cast<int>(db.commonEvents.size()); ++i) commonIds.push_back(i);
    commonEventOrder = ruby18HashOrder(commonIds);
    centerCamera();
}

void Game::refreshEvents() {
    if (sweepIsolated) {
        // The map sweep runs one page at a time in a clean state; a switch or
        // variable change must not start other event pages.
        needRefresh = false;
        return;
    }
    for (RuntimeEvent &ev : events) {
        const rpg::EventPage *p = ev.erased ? nullptr : activePage(*ev.data);
        if (p == ev.page) continue;
        ev.page = p;
        ev.pageIndex = p ? static_cast<int>(p - ev.data->pages.data()) : -1;
        // Game_Event#refresh clears @starting and calls check_event_trigger_auto
        // for the new page, which queues an autorun page.
        ev.starting = p && p->trigger == 3 && p->list.size() > 1;
        ev.parallel.reset();
        ev.mv.routeForcing = false;
        ev.mv.hasSavedRoute = false;
        ev.mv.waitCount = 0;
        ev.mv.hasGraphic = false;
        if (!p) {
            ev.tileId = 0;
            ev.through = true;
            ev.trigger = 0;
            ev.mv.moveType = 0;
            ev.mv.route = rpg::MoveRoute{};
            ev.mv.routeIndex = 0;
            continue;
        }
        ev.tileId = p->tileId;
        ev.through = p->through;
        ev.trigger = p->trigger;
        ev.priorityType = p->priorityType;
        ev.mv.moveSpeed = p->moveSpeed;
        ev.mv.moveFrequency = p->moveFrequency;
        ev.mv.moveType = p->moveType;
        ev.mv.walkAnime = p->walkAnime;
        ev.mv.stepAnime = p->stepAnime;
        ev.mv.directionFix = p->directionFix;
        if (ev.mv.originalPattern != p->pattern) {
            ev.mv.pattern = ev.mv.originalPattern = p->pattern;
        }
        ev.mv.route = p->moveRoute;
        ev.mv.routeIndex = 0;
        if (p->direction >= 2 && ev.originalDir != p->direction) {
            ev.dir = p->direction;
            ev.originalDir = p->direction;
        }
        if (p->trigger == 4) {
            ev.parallel = std::make_unique<Interpreter>();
            ev.parallel->g = this;
            ev.parallel->setup(p->list, ev.data->id);
        }
    }
    refreshCommonEvents();
    needRefresh = false;
}

// Game_Map#refresh also refreshes Game_CommonEvent objects. A parallel common
// event has an interpreter only while it was active at the last refresh;
// switches changed later in the same tick take effect at the next refresh.
void Game::refreshCommonEvents() {
    const size_t count = db.commonEvents.size();
    if (parallelCommon.size() < count) parallelCommon.resize(count);
    commonEventActive.assign(count, false);
    for (size_t i = 1; i < count; ++i) {
        const rpg::CommonEvent &ce = db.commonEvents[i];
        bool active = ce.trigger == 2 && ce.switchId > 0 &&
                      ce.switchId < static_cast<int>(switches.size()) && switches[ce.switchId];
        commonEventActive[i] = active;
        if (!active && parallelCommon[i]) parallelCommon[i].reset();
    }
}

void Game::startEvent(RuntimeEvent &ev) {
    if (!ev.page || ev.page->list.size() <= 1) return;
    ev.starting = true;
    if (ev.trigger < 3) ev.locked = true;
    if (!mapInterp.running) setupStartingEvent();
}

// Game_Interpreter#setup_starting_event: refresh pending event pages first,
// then start the first queued map event.
void Game::setupStartingEvent() {
    if (needRefresh) refreshEvents();
    for (RuntimeEvent &ev : events) {
        if (!ev.starting) continue;
        ev.starting = false;
        if (!ev.page || ev.page->list.size() <= 1) continue;
        mapInterp.setup(ev.page->list, ev.data->id);
        mapInterp.pageIndex = ev.pageIndex;
        return;
    }
    // Then $data_common_events.compact: autorun common events (trigger 1).
    for (size_t i = 1; i < db.commonEvents.size(); ++i) {
        const rpg::CommonEvent &ce = db.commonEvents[i];
        if (ce.trigger != 1) continue;
        if (ce.switchId <= 0 || ce.switchId >= static_cast<int>(switches.size()) ||
            !switches[ce.switchId])
            continue;
        if (ce.list.size() <= 1) continue;
        mapInterp.setup(ce.list, 0);
        return;
    }
}

// Picks the page the debug menu describes and runs: the first page with
// dialogue text, else the first page with commands.
static const rpg::EventPage *debugPickPage(const rpg::EventData &data, int &pageIndex) {
    pageIndex = -1;
    for (size_t i = 0; i < data.pages.size(); ++i) {
        const rpg::EventPage &p = data.pages[i];
        if (p.list.size() <= 1) continue;
        for (const rpg::EventCommand &c : p.list) {
            if ((c.code == 401 || c.code == 405) && !c.s(0).empty()) {
                pageIndex = static_cast<int>(i);
                return &p;
            }
        }
    }
    for (size_t i = 0; i < data.pages.size(); ++i) {
        if (data.pages[i].list.size() > 1) {
            pageIndex = static_cast<int>(i);
            return &data.pages[i];
        }
    }
    return nullptr;
}

bool Game::debugWarp(int targetMap) {
    const rpg::MapData *m = db.map(targetMap);
    if (!m) return false;
    // Keep the player's visible sheet: actor 1 starts with an empty
    // character_name in the data, and the intro or a transfur can set the
    // sheet through a move route (Change Graphic) instead.
    const bool hadGraphic = playerMv.hasGraphic && !playerMv.graphicName.empty();
    const std::string graphicName = playerMv.graphicName;
    const int graphicIndex = playerMv.graphicIndex;
    resetTransientState();
    if (hadGraphic) {
        playerMv.hasGraphic = true;
        playerMv.graphicName = graphicName;
        playerMv.graphicIndex = graphicIndex;
    } else {
        // Same fallback as a direct --map start: without the intro, actor 1
        // has no sheet, so the player would be invisible.
        const int leaderId = party.empty() ? 1 : party[0];
        if (leaderId > 0 && leaderId < static_cast<int>(db.actors.size())) {
            rpg::Actor &leader = db.actors[leaderId];
            if (leader.characterName.empty()) {
                leader.characterName = "01";
                leader.characterIndex = 0;
            }
        }
    }
    needRefresh = false;
    quit = false;
    returnedToTitle = false;
    setupMap(targetMap);
    // Land on the walkable tile nearest the map centre.
    int sx = m->width / 2, sy = m->height / 2;
    bool found = false;
    const int radius = std::max(m->width, m->height);
    for (int r = 0; r <= radius && !found; ++r) {
        for (int dy = -r; dy <= r && !found; ++dy) {
            for (int dx = -r; dx <= r && !found; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                int tx = sx + dx, ty = sy + dy;
                if (tx < 0 || ty < 0 || tx >= m->width || ty >= m->height) continue;
                if (!playerPassable(tx, ty, 1)) continue;
                sx = tx;
                sy = ty;
                found = true;
            }
        }
    }
    placePlayer(sx, sy, 2);
    fade = 0.0;
    fadeOutFrames = fadeInFrames = 0;
    startFade(255.0, 20);
    return true;
}

bool Game::debugPlayEvent(int targetMap, int eventId) {
    if (!debugWarp(targetMap)) return false;
    RuntimeEvent *ev = eventById(eventId);
    if (!ev || !ev->data) return false;
    const rpg::EventData &data = *ev->data;
    // Use the same page rule as debugEventPreview, so the list label and the
    // scene that runs describe the same page even when no page is active yet.
    int pageIndex = -1;
    const rpg::EventPage *page = debugPickPage(data, pageIndex);
    if (!page) return false;
    if (page == ev->page && ev->trigger == 4) {
        // Parallel process: let the event's own interpreter run the page so
        // the scene does not run twice.
        ev->parallel = std::make_unique<Interpreter>();
        ev->parallel->g = this;
        ev->parallel->setup(page->list, data.id);
        ev->parallel->pageIndex = pageIndex;
        return ev->parallel->running;
    }
    // Stand next to the event, facing it, when a free tile exists.
    static const int kDx[4] = {0, 0, -1, 1};
    static const int kDy[4] = {1, -1, 0, 0};
    static const int kDir[4] = {8, 2, 6, 4};
    for (int i = 0; i < 4; ++i) {
        int nx = ev->x + kDx[i], ny = ev->y + kDy[i];
        if (!map || nx < 0 || ny < 0 || nx >= map->width || ny >= map->height) continue;
        if (!playerPassable(nx, ny, 1)) continue;
        placePlayer(nx, ny, kDir[i]);
        break;
    }
    mapInterp.clear();
    mapInterp.g = this;
    mapInterp.setup(page->list, data.id);
    mapInterp.pageIndex = pageIndex;
    return mapInterp.running;
}

// Prepares one clean state for the map sweep. The map stays loaded: the
// state goes back to a new game (seed, switches, variables, self switches,
// party, actors, screen state), every event drops its runtime state, and auto
// triggers are off so only the page the tool starts runs.
void Game::sweepReset() {
    seedRubyRandom(randomSeed);
    std::fill(switches.begin(), switches.end(), false);
    std::fill(variables.begin(), variables.end(), 0);
    selfSwitches.clear();
    party = db.system.partyMembers;
    db.actors = defaultActors;
    if (db.actors.size() > 1) db.actors[1].name = playerName.empty() ? "Colin" : playerName;
    gold = 0;
    steps = 0;
    frameCount = 0;
    saveCount = 0;
    noTitleEasterEgg = false;
    quit = false;
    returnedToTitle = false;
    transcript.clear();
    currentBgm.clear();
    currentBgs.clear();
    bgmPausedForMe = false;
    bgmFadeFrames = bgmFadeTotal = 0;
    bgsFadeFrames = bgsFadeTotal = 0;
    resetTransientState();
    fade = 255.0;
    fadeOutFrames = fadeInFrames = 0;
    mapInterp.clear();
    mapInterp.g = this;
    parallelCommon.clear();
    commonEventActive.clear();
    for (RuntimeEvent &ev : events) {
        ev.erased = false;
        ev.starting = false;
        ev.locked = false;
        ev.parallel.reset();
        ev.balloonId = 0;
        ev.balloonTimer = 0;
        ev.animationId = 0;
        ev.x = ev.data->x;
        ev.y = ev.data->y;
        ev.dir = 2;
        ev.originalDir = 2;
        ev.page = nullptr;
        ev.pageIndex = -1;
        ev.tileId = 0;
        ev.priorityType = 1;
        ev.through = true;
        ev.trigger = 0;
        ev.mv = MoveState{};
        ev.mv.realX = ev.x * 256;
        ev.mv.realY = ev.y * 256;
    }
    rebuildEventIndex();
    refreshCommonEvents();
    for (auto &p : parallelCommon) p.reset();
    needRefresh = false;
    // Stand on a walkable tile near the centre, like debugWarp.
    int sx = map ? map->width / 2 : 0, sy = map ? map->height / 2 : 0;
    if (map) {
        bool found = false;
        const int radius = std::max(map->width, map->height);
        for (int r = 0; r <= radius && !found; ++r) {
            for (int dy = -r; dy <= r && !found; ++dy) {
                for (int dx = -r; dx <= r && !found; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    int tx = sx + dx, ty = sy + dy;
                    if (tx < 0 || ty < 0 || tx >= map->width || ty >= map->height) continue;
                    if (!playerPassable(tx, ty, 1)) continue;
                    sx = tx;
                    sy = ty;
                    found = true;
                }
            }
        }
    }
    placePlayer(sx, sy, 2);
    resetWeatherSprites();
    updateWeatherSprites();
}

bool Game::sweepStartPage(int eventId, int pageIndex) {
    RuntimeEvent *ev = eventById(eventId);
    if (!ev || !ev->data) return false;
    if (pageIndex < 0 || pageIndex >= static_cast<int>(ev->data->pages.size())) return false;
    const rpg::EventPage &p = ev->data->pages[pageIndex];
    if (p.list.size() <= 1) return false;
    // Give the event the page's visible state, like refreshEvents does for an
    // active page, so position, direction and passability commands see it.
    ev->page = &p;
    ev->pageIndex = pageIndex;
    ev->tileId = p.tileId;
    ev->through = p.through;
    ev->priorityType = p.priorityType;
    ev->mv.moveSpeed = p.moveSpeed;
    ev->mv.moveFrequency = p.moveFrequency;
    ev->mv.moveType = p.moveType;
    ev->mv.walkAnime = p.walkAnime;
    ev->mv.stepAnime = p.stepAnime;
    ev->mv.directionFix = p.directionFix;
    if (ev->mv.originalPattern != p.pattern) ev->mv.pattern = ev->mv.originalPattern = p.pattern;
    ev->mv.route = p.moveRoute;
    ev->mv.routeIndex = 0;
    if (p.direction >= 2) ev->dir = p.direction;
    // Stand next to the event, facing it, when a free tile exists (the same
    // rule as the debug menu's play-event path).
    if (map) {
        static const int kDx[4] = {0, 0, -1, 1};
        static const int kDy[4] = {1, -1, 0, 0};
        static const int kDir[4] = {8, 2, 6, 4};
        for (int i = 0; i < 4; ++i) {
            int nx = ev->x + kDx[i], ny = ev->y + kDy[i];
            if (nx < 0 || ny < 0 || nx >= map->width || ny >= map->height) continue;
            if (!playerPassable(nx, ny, 1)) continue;
            placePlayer(nx, ny, kDir[i]);
            break;
        }
    }
    mapInterp.clear();
    mapInterp.g = this;
    mapInterp.setup(p.list, eventId);
    mapInterp.pageIndex = pageIndex;
    return mapInterp.running;
}

std::string Game::debugEventPreview(const rpg::EventData &data) const {
    int pageIndex = -1;
    const rpg::EventPage *picked = debugPickPage(data, pageIndex);
    if (!picked) return "";
    for (const rpg::EventCommand &c : picked->list) {
        if (c.code != 401 && c.code != 405) continue;
        std::string text = localizeText(c.s(0));
        std::string out;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '\\' && i + 1 < text.size()) {
                // Drop display control codes such as \C[1], \! and \|.
                char next = text[++i];
                if (next == 'C' && i + 1 < text.size() && text[i + 1] == '[') {
                    size_t close = text.find(']', i + 2);
                    if (close != std::string::npos) i = close;
                }
                continue;
            }
            if (text[i] == '\n' || text[i] == '\r') break;
            out += text[i];
        }
        size_t a = out.find_first_not_of(" \t");
        if (a == std::string::npos) continue;
        size_t b = out.find_last_not_of(" \t");
        return out.substr(a, b - a + 1);
    }
    return "";
}

void Game::updateEvents(bool extraTick) {
    for (size_t ei = 0; ei < events.size(); ++ei) {
        RuntimeEvent &ev = events[ei];
        if (ev.erased || !ev.page) continue;
        updateMoveState(ev.mv, ev.x, ev.y, ev.dir, &ev);
        // Return to Title (command 354) sets quit inside the interpreter, but
        // the same frame can run more map ticks (Ctrl skips several), and the
        // title fade still updates the map. Do not start an autorun page then.
        if (ev.trigger == 3 && !quit) startEvent(ev);
        if (ev.parallel) {
            if (!ev.parallel->running) {
                ev.parallel->setup(ev.page->list, ev.data->id);
                ev.parallel->pageIndex = ev.pageIndex;
            }
            ev.parallel->update(extraTick);
        }
    }
}

void Game::updatePlayer() {
    bool lastMoving = playerMoving();
    int lastRealX = playerMv.realX, lastRealY = playerMv.realY;
    updateMoveState(playerMv, playerX, playerY, playerDir, nullptr);
    // Game_Player#update_scroll: the camera follows the player near the centre
    // of the view, and stays where a Scroll Map command left it otherwise.
    int beforeDisplayX = displayX, beforeDisplayY = displayY;
    int ax1 = lastRealX - displayX, ay1 = lastRealY - displayY;
    int ax2 = playerMv.realX - displayX, ay2 = playerMv.realY - displayY;
    auto maxDisplayX = [&]() { return std::max(0, ((map ? map->width : 17) - 17) * 256); };
    auto maxDisplayY = [&]() { return std::max(0, ((map ? map->height : 13) - 13) * 256); };
    if (ay2 > ay1 && ay2 > kCenterY) displayY = std::min(displayY + (ay2 - ay1), maxDisplayY());
    if (ax2 < ax1 && ax2 < kCenterX) displayX = std::max(displayX - (ax1 - ax2), 0);
    if (ax2 > ax1 && ax2 > kCenterX) displayX = std::min(displayX + (ax2 - ax1), maxDisplayX());
    if (ay2 < ay1 && ay2 < kCenterY) displayY = std::max(displayY - (ay1 - ay2), 0);
    parallaxX += displayX - beforeDisplayX;
    parallaxY += displayY - beforeDisplayY;
    // Game_Player#update_nonmoving: touch events run when a step ends and no
    // event is running.
    if (!mapInterp.running && !playerMoving() && lastMoving) checkTouch();
    // Game_Player#move_by_input clears $isNotMovable once the player can act.
    if (!mapInterp.running && !messageOpen() && !transferActive() && !playerMv.routeForcing &&
        !playerMoving())
        isNotMovable = false;
}

// One common event's lifecycle: run while its switch is ON, clear when OFF.
void Game::updateCommonEventSlot(size_t i, bool extraTick) {
    const rpg::CommonEvent &ce = db.commonEvents[i];
    auto &p = parallelCommon[i];
    // Only trigger-2 common events have an interpreter, and only while they
    // were active at the last Game_Map#refresh. Trigger-1 autorun common
    // events start from Game_Interpreter#setup_starting_event.
    if (ce.trigger != 2 || !commonEventActive[i]) {
        if (p) p.reset();
        return;
    }
    if (!p) {
        p = std::make_unique<Interpreter>();
        p->g = this;
    }
    if (!p->running) p->setup(ce.list, 0);
    p->update(extraTick);
}

void Game::updateCommonEvents(bool extraTick) {
    const size_t count = db.commonEvents.size();
    auto runId = [&](size_t i) {
        if (i == 0 || i >= count || db.commonEvents[i].list.empty()) return;
        // Timing v8.6/v8.10: CE10 and CE12..CE17 are helper UI events and run
        // once per rendered frame in updateUiCommonEvents(). CE11 (heartbeat /
        // slow motion) stays in the logic path, like the original script.
        if (i >= 10 && i <= 17 && i != 11) return;
        updateCommonEventSlot(i, extraTick);
    };
    if (!commonEventOrder.empty()) {
        for (int id : commonEventOrder) {
            if (id <= 0 || static_cast<size_t>(id) >= count) continue;
            runId(static_cast<size_t>(id));
        }
        return;
    }
    for (size_t i = 1; i < count; ++i) runId(i);
}

void Game::updateUiCommonEvents() {
    if (!map) return;
    for (size_t i = 10; i <= 17; ++i) {
        if (i == 11) continue;
        if (i >= db.commonEvents.size()) break;
        if (db.commonEvents[i].list.empty()) continue;
        updateCommonEventSlot(i, false);
    }
}

void Game::applyTransfer() {
    int id = transferMap;
    if (map && id == mapId) {
        // RGSS keeps the map when a transfer targets the same map, but
        // Scene_Map#update_transfer_player still calls autoplay and later
        // creates a new Spriteset_Map.
        placePlayer(transferX, transferY, transferDir);
        loadMapAssets(*map);
        ++spritesetGeneration;
        return;
    }
    // The original keeps the running event interpreter across a transfer, so
    // commands after "Transfer Player" continue on the new map. Copy its
    // command list first when it belongs to the old map's page.
    Interpreter running = std::move(mapInterp);
    running.list.detach();
    setupMap(id);
    mapInterp = std::move(running);
    if (map) placePlayer(transferX, transferY, transferDir);
}

void Game::beginTransfer() {
    // Scene_Map#update_transfer_player: fade = (Graphics.brightness > 0).
    queuedTransfer = false;
    transferFadeIn = graphicsBrightness > 0.5;
    transferNeedsSwitch = true;
    if (transferFadeIn) {
        transferPhase = 1;
        transferTimer = 30;
    } else {
        transferPhase = 2;
        transferTimer = 15;
        graphicsBrightness = 0.0;
    }
}

// One frame of Scene_Map#update_transfer_player. The original runs fadeout's
// 30 update_basic calls (old map), performs the transfer, runs
// $game_map.update once, waits 15 frames, creates a new Spriteset_Map and
// runs fadein's 30 update_basic calls (new map). update_basic updates the map
// and spriteset but not the interpreter or player.
void Game::updateTransfer() {
    if (transferPhase == 1) {
        int idx = std::max(0, std::min(29, 30 - transferTimer));
        graphicsBrightness = 255.0 - (255 * idx) / 30;
        updateMapStep(true);
        --transferTimer;
        if (transferTimer <= 0) {
            transferPhase = 2;
            transferTimer = 15;
        }
        return;
    }
    if (transferPhase == 2) {
        graphicsBrightness = 0.0;
        if (transferNeedsSwitch) {
            transferNeedsSwitch = false;
            applyTransfer();
            resetWeatherSprites();   // @spriteset.dispose before perform_transfer
            // $game_map.autoplay (setupMap loads the new map's audio;
            // applyTransfer does it for same-map transfers), then map.update.
            updateMapStep(false);
        }
        --transferTimer;
        if (transferTimer <= 0) {
            if (transferFadeIn) {
                transferPhase = 3;
                transferTimer = 30;
            } else {
                // Spriteset_Map.new is created when the wait ends.
                resetWeatherSprites();
                transferPhase = 0;
                transferTimer = 0;
            }
        }
        return;
    }
    if (transferPhase == 3) {
        if (transferTimer == 30) resetWeatherSprites();   // @spriteset = Spriteset_Map.new
        int idx = std::max(0, std::min(29, 30 - transferTimer));
        graphicsBrightness = (255 * idx) / 30;
        updateMapStep(true);
        --transferTimer;
        if (transferTimer <= 0) {
            transferPhase = 0;
            transferTimer = 0;
        }
    }
}

void Game::update() {
    ++frameCount;
    if (quit) return;
    updateSounds();
    if (transferActive()) {
        updateTransfer();
        return;
    }
    graphicsBrightness = 255.0;
    spriteEaseActive = speedRatioActual < 0;
    updateSpeedControl();
    updateSkipState();
    updateSkipIcon();
    updateMessage();
    if (!map) return;

    // Timing's per-render-frame tick plan. World and player each have their
    // own slow-motion counter; the map interpreter follows the world ticks
    // unless @cantSpeedUp / @cantSpeedDown keep it on the normal path.
    bool fadeBusy = screenFadeBusy();
    int rNpc = speedRatioActual + speedRatioSkipActual;
    int rPl = speedRatioPlayerActual + speedRatioSkipActual;
    int tNpc = timingTicks(rNpc, ggCntNpc);
    int tPl = timingTicks(rPl, ggCntPl);
    int tInt = tNpc;
    if (mapInterp.cantSpeedUp && tInt > 1) tInt = 1;
    if (mapInterp.cantSpeedDown && tInt < 1) tInt = 1;
    // Timing v8.6 A: while a screen fade/tone/flash/picture move is running,
    // acceleration is clamped to normal speed (slow motion is not clamped).
    if (fadeBusy) {
        if (tNpc > 1) tNpc = 1;
        if (tPl > 1) tPl = 1;
        if (tInt > 1) tInt = 1;
    }
    int n = std::max(1, std::max(tNpc, std::max(tPl, tInt)));
    for (int i = 0; i < n; ++i) {
        bool extra = i > 0;
        updateTick(i < tNpc, i < tInt && !transferActive() && !queuedTransfer, extra);
        // Game_Map#update ends with @screen.update. Running it once per
        // rendered frame makes a 1-frame tint/tone change show on the same
        // frame, so the intro puddle never flashes before the black tint.
        if (i == 0) updateScreenEffects();
        if (i < tPl) updatePlayer();
        if (transferActive() || pendingScene != SceneRequest::None) break;
    }
    // Spriteset_Map#update advances Spriteset_Weather once per rendered
    // frame, after the logic ticks and before the UI window.
    updateWeatherSprites();
    // Timing v8.5: on a slow-motion frame (no map tick) while a screen fade is
    // running, waiting interpreters consume one wait step for this frame.
    if (tNpc == 0 && fadeBusy) topUpSlowWaits();
    // Timing v8.6 B / v8.10: helper UI common events run once per frame.
    // The original runs them after the whole transfer in the same outer
    // update, so skip the command frame when a transfer starts.
    if (!transferActive()) updateUiCommonEvents();
    updateAnimations();
    // A transfer queued during fade-in waits through one full normal outer
    // frame, then Scene_Map#update_transfer_player starts it at the frame end.
    if (queuedTransfer) beginTransfer();
}

// Game_Map#update: refresh, scroll, events and common events, parallax and
// Game_Screen#update. updateSprites adds Spriteset_Map#update (weather
// particles and character animations).
void Game::updateMapStep(bool updateSprites) {
    if (!map) return;
    if (needRefresh) refreshEvents();
    updateMapScroll();
    updateEvents();
    updateCommonEvents();
    if (map->parallaxLoopX) parallaxX += map->parallaxSx * 4;
    if (map->parallaxLoopY) parallaxY += map->parallaxSy * 4;
    updateScreenEffects();
    updateWeatherScreen();
    if (updateSprites) {
        updateWeatherSprites();
        updateAnimations();
    }
}

// Scene_Map#update_basic during the custom fadeout to the title: map scroll,
// events, common events, parallax and screen effects, but no interpreter or
// player update.
void Game::updateMapOnly() {
    updateMapStep(true);
}

// One logic tick from the Timing tick plan: map scroll, event pages, events,
// common events, the map interpreter, parallax drift and the fade guard.
void Game::updateTick(bool doMap, bool doInterp, bool extraTick) {
    if (!map) return;
    // Timing's Scene_Map#update loop advances the map interpreter before
    // $game_map.update (events and common events) on each logic tick. An idle
    // main interpreter still runs setup_starting_event.
    if (doInterp) {
        mapInterp.update(extraTick);
    }
    if (doMap) {
        if (needRefresh) refreshEvents();
        updateMapScroll();
        updateEvents(extraTick);
        updateCommonEvents(extraTick);
    }
    if (doMap) {
        // Game_Map#update_parallax: looping layers drift at sx/sy * 4 per tick.
        if (map->parallaxLoopX) parallaxX += map->parallaxSx * 4;
        if (map->parallaxLoopY) parallaxY += map->parallaxSy * 4;
        // Game_Map#update ends with @screen.update once per logic tick.
        updateWeatherScreen();
    }
    // The original clears the fade guard once the main interpreter is idle.
    if ((doMap || doInterp) && fadeIOEventId >= 0 && mainInterpreterReady()) fadeIOEventId = -1;
}

void Game::startScroll(int dir, int distance, int speed) {
    scrollDir = dir;
    scrollRest = std::max(0, distance) * 256;
    scrollSpeed = std::max(0, speed);
}

void Game::updateMapScroll() {
    if (scrollRest <= 0 || !map) return;
    int distance = 1 << std::min(scrollSpeed, 10);
    int beforeX = displayX, beforeY = displayY;
    int maxX = std::max(0, (map->width - 17) * 256);
    int maxY = std::max(0, (map->height - 13) * 256);
    switch (scrollDir) {
    case 2: displayY = std::min(displayY + distance, maxY); break;   // down
    case 4: displayX = std::max(displayX - distance, 0); break;      // left
    case 6: displayX = std::min(displayX + distance, maxX); break;   // right
    case 8: displayY = std::max(displayY - distance, 0); break;      // up
    default: break;
    }
    parallaxX += displayX - beforeX;
    parallaxY += displayY - beforeY;
    scrollRest = std::max(0, scrollRest - distance);
}

void Game::centerCamera() {
    int maxX = map ? std::max(0, (map->width - 17) * 256) : 0;
    int maxY = map ? std::max(0, (map->height - 13) * 256) : 0;
    displayX = std::max(0, std::min(playerX * 256 - kCenterX, maxX));
    displayY = std::max(0, std::min(playerY * 256 - kCenterY, maxY));
    parallaxX = displayX;
    parallaxY = displayY;
}

// Timing update_speedControl: a non-movable moment ends W slow motion
// ($isSpeeded = 0, $isAllRight = 0) so events such as CE11 can stop cleanly.
void Game::updateSpeedControl() {
    if (isSpeeded && isNotMovable) {
        isSpeeded = false;
        isAllRight = 0;
    }
    speedRatioActual = isSpeeded ? -2 : 0;   // $speedRatio = -2
    speedRatioPlayerActual = 0;              // $speedRatioPlayer = 0
}

void Game::updateSkipState() {
    bool active = skipHeld && isNotMovable && !isSpeeded && fadeIOEventId < 0;
    speedRatioSkipActual = active ? 2 : 0;   // $speedRatioSkip = 2
}

// Timing state that is reset on a new game, title scene or load. Save count
// and $noTitleEasterEgg are handled by their owners (newGame / title).
void Game::resetTimingState() {
    skipHeld = false;
    heldButtons = 0;
    isNotMovable = false;
    isSpeeded = false;
    isAllRight = 0;
    speedRatioSkipActual = speedRatioActual = speedRatioPlayerActual = 0;
    spriteEaseActive = false;
    ggCntNpc = ggCntPl = 0;
    fadeIOEventId = -1;
    skipIconAnim = skipIconGap = 0;
    pendingLoadSlot = -2;
}

// GG.ticks: ratio 0 = 1 tick; > 0 = 2^ratio ticks; < 0 = 1 tick every
// 2^-ratio rendered frames (using that subsystem's own counter).
int Game::timingTicks(int ratio, int &counter) {
    if (ratio == 0) return 1;
    if (ratio > 0) return 1 << std::min(ratio, 8);
    int n = 1 << std::min(-ratio, 8);
    ++counter;
    return (counter % n == 0) ? 1 : 0;
}

// Timing v8.5 gg85_fade_busy: screen brightness fade, tone, flash or any
// picture move/tone still running (picture 10, the skip arrow, is excluded).
bool Game::screenFadeBusy() const {
    if (fadeOutFrames > 0 || fadeInFrames > 0 || toneFrames > 0 || flashFrames > 0) return true;
    for (const auto &kv : pictures) {
        const PictureState &p = kv.second;
        if (p.number == 10) continue;
        if (p.moveFrames > 0 || p.toneFrames > 0) return true;
    }
    return false;
}

// Timing v8.5 gg85_kick_wait: one extra wait step on slow-motion frames so
// waits stay in step with a screen fade that runs at normal frame speed.
void Game::topUpSlowWaits() {
    auto kick = [](Interpreter *it) {
        if (!it || !it->running || it->waitCount <= 0) return;
        --it->waitCount;
    };
    if (mapInterp.running) kick(&mapInterp);
    for (RuntimeEvent &ev : events)
        if (ev.parallel) kick(ev.parallel.get());
    for (auto &p : parallelCommon)
        if (p) kick(p.get());
}

// Timing patch v8.3, part A: while switch 313 is OFF the common event that
// draws the fast-forward arrow does not run, so the patch drives picture 10
// itself: show at x=-30, slide to -10 (10 frames), drift to 10 (10 frames),
// drift to 30 while fading out (10 frames), erase, wait 10 frames, repeat.
// If Ctrl is released mid-way, it fades out where it is and erases.
// When switch 313 is ON the helper UI is unlocked and CE12 owns picture 10.
void Game::updateSkipIcon() {
    if (!map) return;
    bool skipOn = skipActive();
    bool unlocked = switches.size() > 313 && switches[313];
    if (unlocked) {
        skipIconAnim = 0;
        skipIconGap = 0;
        return;
    }
    auto get = [&]() -> PictureState * {
        auto it = pictures.find(10);
        return it == pictures.end() ? nullptr : &it->second;
    };
    auto move = [&](double x, double y, double opacity) {
        PictureState *p = get();
        if (!p) return;
        p->targetX = x;
        p->targetY = y;
        p->targetZoomX = 100;
        p->targetZoomY = 100;
        p->targetOpacity = opacity;
        p->moveFrames = 10;
    };
    auto fadeOutInPlace = [&]() {
        PictureState *p = get();
        double x = p ? p->x : 0;
        move(x, 0, 0);
        skipIconAnim = 5;
    };
    bool moving = false;
    if (PictureState *p = get()) moving = p->moveFrames > 0;
    switch (skipIconAnim) {
    case 0:   // off
        if (skipOn) {
            PictureState &p = pictures[10];
            p = PictureState{};
            p.number = 10;
            p.name = "771";
            p.origin = 0;
            p.x = -30;
            p.y = 0;
            p.zoomX = p.zoomY = 100;
            p.opacity = 0;
            p.blend = 0;
            p.targetX = p.x; p.targetY = p.y;
            p.targetZoomX = p.zoomX; p.targetZoomY = p.zoomY;
            p.targetOpacity = p.opacity;
            move(-10, 0, 255);
            skipIconAnim = 1;
        } else if (PictureState *p = get(); p && p->name == "771") {
            pictures.erase(10);
        }
        break;
    case 1:   // sliding in
        if (!skipOn) fadeOutInPlace();
        else if (!moving) { move(10, 0, 255); skipIconAnim = 2; }
        break;
    case 2:   // drifting to the right
        if (!skipOn) fadeOutInPlace();
        else if (!moving) { move(30, 0, 0); skipIconAnim = 3; }
        break;
    case 3:   // fading out while moving
        if (!skipOn) fadeOutInPlace();
        else if (!moving) { pictures.erase(10); skipIconGap = 0; skipIconAnim = 4; }
        break;
    case 4:   // gap between flashes
        if (!skipOn) skipIconAnim = 0;
        else if (++skipIconGap >= 10) skipIconAnim = 0;
        break;
    case 5:   // fading out in place
        if (!moving) {
            if (PictureState *p = get(); p && p->name == "771") pictures.erase(10);
            skipIconAnim = 0;
        }
        break;
    default:
        skipIconAnim = 0;
        break;
    }
}

bool Game::mainInterpreterReady() const {
    if (!mapInterp.running) return true;
    if (mapInterp.messageWaiting) return false;
    if (mapInterp.movingTarget != -2) return false;
    if (mapInterp.waitCount > 0) return false;
    return true;
}

// Evaluates the small set of Ruby script conditions used by this game's
// common events: $isSpeeded, $isAllRight, $isNotMovable, $speedRatioSkipActual
// and friends, with ==, !=, <, <=, >, >=, ! and a number.
bool Game::evalScriptCondition(const std::string &raw) const {
    std::string s = raw;
    size_t hash = s.find('#');
    if (hash != std::string::npos) s = s.substr(0, hash);
    auto trim = [](std::string &t) {
        size_t a = t.find_first_not_of(" \t\r\n");
        size_t b = t.find_last_not_of(" \t\r\n");
        if (a == std::string::npos) t.clear();
        else t = t.substr(a, b - a + 1);
    };
    trim(s);
    if (s.empty()) return false;
    if (s[0] == '!') return !evalScriptCondition(s.substr(1));
    if (s.rfind("not ", 0) == 0) return !evalScriptCondition(s.substr(4));
    // Split a simple top-level && / || chain.
    size_t op = s.find("&&");
    if (op != std::string::npos)
        return evalScriptCondition(s.substr(0, op)) && evalScriptCondition(s.substr(op + 2));
    op = s.find("||");
    if (op != std::string::npos)
        return evalScriptCondition(s.substr(0, op)) || evalScriptCondition(s.substr(op + 2));

    if (s.empty() || s[0] != '$') return false;
    size_t p = 1;
    while (p < s.size() && (std::isalnum(static_cast<unsigned char>(s[p])) || s[p] == '_')) ++p;
    std::string name = s.substr(1, p - 1);
    long long value = 0;
    bool known = true;
    if (name == "isSpeeded") value = isSpeeded ? 1 : 0;
    else if (name == "isAllRight") value = isAllRight;
    else if (name == "isNotMovable") value = isNotMovable ? 1 : 0;
    else if (name == "speedRatioSkipActual") value = speedRatioSkipActual;
    else if (name == "speedRatioActual") value = speedRatioActual;
    else if (name == "speedRatioPlayerActual") value = speedRatioPlayerActual;
    else if (name == "fadeIOEventId") value = fadeIOEventId;
    else if (name == "game_switches") known = false;   // not needed by this game
    else known = false;
    if (!known) return false;

    std::string rest = s.substr(p);
    trim(rest);
    if (rest.empty()) return value != 0;
    std::string oper;
    for (const char *candidate : {"==", "!=", ">=", "<=", ">", "<"}) {
        if (rest.rfind(candidate, 0) == 0) {
            oper = candidate;
            rest = rest.substr(oper.size());
            break;
        }
    }
    if (oper.empty()) return false;
    trim(rest);
    if (rest.empty()) return false;
    char *endp = nullptr;
    long long rhs = std::strtoll(rest.c_str(), &endp, 10);
    if (endp == rest.c_str()) return false;
    if (oper == "==") return value == rhs;
    if (oper == "!=") return value != rhs;
    if (oper == ">=") return value >= rhs;
    if (oper == "<=") return value <= rhs;
    if (oper == ">") return value > rhs;
    return value < rhs;
}

std::string Game::localizeText(const std::string &text) const {
    return translation.translate(text);
}

// Expands the RGSS message control codes (\C, \V, \N, \G ...) so the text
// reads correctly in a terminal.
std::string Game::formatText(const std::string &text) const {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 >= text.size()) {
            out += text[i];
            continue;
        }
        char c = text[++i];
        auto number = [&](int def = 0) -> int {
            int value = 0;
            bool any = false;
            while (i + 1 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '9') {
                value = value * 10 + (text[++i] - '0');
                any = true;
            }
            return any ? value : def;
        };
        switch (c) {
        case 'V': {
            int id = number();
            out += std::to_string(id >= 0 && id < static_cast<int>(variables.size()) ? variables[id] : 0);
            break;
        }
        case 'N': {
            int id = number();
            out += actorName(id);
            break;
        }
        case 'G':
            out += std::to_string(gold);
            break;
        case 'C': case 'I': case 'S': case 'Z': case 'K':
            // colour / icon / size / coordinate: no terminal equivalent.
            if (i + 1 < text.size() && text[i + 1] == '[') {
                while (i + 1 < text.size() && text[++i] != ']') {}
            } else {
                number();
            }
            break;
        case '\n': case '\r':
            out += ' ';  // line break
            break;
        default:
            // \| \. \! \> \< \^ \{ \} \$ and unknown escapes: drop them
            break;
        }
    }
    if (!playerName.empty()) {
        if (playerName != "Colin") out = replaceAll(out, "Colin", playerName);
        out = replaceAll(out, "\xE6\x9F\xAF\xE6\x9E\x97", playerName);
    }
    return out;
}

void Game::message(const std::string &text) {
    std::string line = formatText(localizeText(text));
    transcript.push_back(line);
    traceText(line);
    if (quiet) return;
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
}

void Game::choice(const std::vector<std::string> &options, int &answer, int cancelType) {
    std::vector<std::string> localized;
    localized.reserve(options.size());
    for (size_t i = 0; i < options.size(); ++i) {
        localized.push_back(localizeText(options[i]));
        std::string line = "  [" + std::to_string(i + 1) + "] " + formatText(localized.back());
        transcript.push_back(line);
        if (!quiet) std::printf("%s\n", line.c_str());
    }
    int picked;
    if (!choiceQueue.empty()) {
        picked = choiceQueue.front();
        choiceQueue.erase(choiceQueue.begin());
    } else {
        picked = defaultChoice;
    }
    // 4 is the scripted/pressed Cancel key: it selects the listed cancel
    // choice when one is set (Window_Message passes cancel_type - 1), or the
    // When Cancel branch (4) when cancel_type is 5.
    if (picked == 4 && cancelType > 0) {
        answer = cancelType - 1;
    } else {
        answer = picked;
        if (!options.empty())
            answer = std::max(0, std::min<int>(answer, static_cast<int>(options.size()) - 1));
    }
    traceChoice(localized, answer);
}

static int utf8Count(const std::string &s) {
    int n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}

void Game::startFade(double target, int frames) {
    if (frames <= 0) {
        fade = target;
        fadeOutFrames = fadeInFrames = 0;
    } else if (target <= 0) {
        fadeOutFrames = frames;
        fadeInFrames = 0;
    } else {
        fadeInFrames = frames;
        fadeOutFrames = 0;
    }
}

void Game::startTint(const ScreenTone &target, int frames) {
    toneTarget = target;
    toneFrames = std::max(0, frames);
    if (toneFrames == 0) tone = toneTarget;
}

void Game::startFlash(int r, int g, int b, int a, int frames) {
    flashR = std::max(0, std::min(r, 255));
    flashG = std::max(0, std::min(g, 255));
    flashB = std::max(0, std::min(b, 255));
    flashA = std::max(0, std::min(a, 255));
    flashFrames = std::max(0, frames);
    if (flashFrames == 0) flashA = 0;
}

void Game::startShake(int power, int speed, int frames) {
    shakePower = std::max(0, power);
    shakeSpeed = std::max(1, speed);
    shakeFrames = std::max(0, frames);
    shake = 0.0;
    shakeDirection = 1;
}

void Game::updateScreenEffects() {
    if (fadeOutFrames >= 1) {
        fade = fade * (fadeOutFrames - 1) / fadeOutFrames;
        --fadeOutFrames;
    }
    if (fadeInFrames >= 1) {
        fade = (fade * (fadeInFrames - 1) + 255.0) / fadeInFrames;
        --fadeInFrames;
    }
    if (toneFrames >= 1) {
        int d = toneFrames;
        tone.r = (tone.r * (d - 1) + toneTarget.r) / d;
        tone.g = (tone.g * (d - 1) + toneTarget.g) / d;
        tone.b = (tone.b * (d - 1) + toneTarget.b) / d;
        tone.gray = (tone.gray * (d - 1) + toneTarget.gray) / d;
        --toneFrames;
    }
    if (flashFrames >= 1) {
        flashA = static_cast<int>(flashA * (flashFrames - 1) / flashFrames);
        --flashFrames;
    }
    if (shakeFrames >= 1 || shake != 0.0) {
        double delta = shakePower * shakeSpeed * shakeDirection / 10.0;
        if (shakeFrames <= 1 && shake * (shake + delta) < 0) shake = 0;
        else shake += delta;
        if (shake > shakePower * 2) shakeDirection = -1;
        if (shake < -shakePower * 2) shakeDirection = 1;
        if (shakeFrames >= 1) --shakeFrames;
    }
    for (auto &kv : pictures) {
        PictureState &p = kv.second;
        if (p.moveFrames >= 1) {
            int d = p.moveFrames;
            p.x = (p.x * (d - 1) + p.targetX) / d;
            p.y = (p.y * (d - 1) + p.targetY) / d;
            p.zoomX = (p.zoomX * (d - 1) + p.targetZoomX) / d;
            p.zoomY = (p.zoomY * (d - 1) + p.targetZoomY) / d;
            p.opacity = (p.opacity * (d - 1) + p.targetOpacity) / d;
            --p.moveFrames;
        }
        if (p.toneFrames >= 1) {
            int d = p.toneFrames;
            p.tone.r = (p.tone.r * (d - 1) + p.toneTarget.r) / d;
            p.tone.g = (p.tone.g * (d - 1) + p.toneTarget.g) / d;
            p.tone.b = (p.tone.b * (d - 1) + p.toneTarget.b) / d;
            p.tone.gray = (p.tone.gray * (d - 1) + p.toneTarget.gray) / d;
            --p.toneFrames;
        }
        if (p.rotateSpeed != 0) {
            p.angle += p.rotateSpeed / 2.0;
            while (p.angle < 0) p.angle += 360.0;
            p.angle = std::fmod(p.angle, 360.0);
        }
    }
    // Balloon icons play 8 frames of 8 ticks plus a short pause (76 ticks).
    auto tickBalloon = [](int &id, int &timer) {
        if (id <= 0) return;
        ++timer;
        if (timer >= 76) {
            id = 0;
            timer = 0;
        }
    };
    tickBalloon(playerBalloonId, playerBalloonTimer);
    for (RuntimeEvent &ev : events) tickBalloon(ev.balloonId, ev.balloonTimer);
}

void Game::screenWeather(int type, int power, int duration) {
    // Game_Screen#weather
    weatherTypeTarget = type;
    if (weatherTypeTarget != 0) weatherType = weatherTypeTarget;
    weatherMaxTarget = weatherTypeTarget == 0 ? 0.0 : (power + 1) * 4.0;
    weatherDuration = duration;
    if (weatherDuration == 0) {
        weatherType = weatherTypeTarget;
        weatherMax = weatherMaxTarget;
    }
}

void Game::updateWeatherScreen() {
    // Game_Screen#update_weather, called at the end of Game_Map#update.
    if (weatherDuration >= 1) {
        int d = weatherDuration;
        weatherMax = (weatherMax * (d - 1) + weatherMaxTarget) / d;
        --weatherDuration;
        if (weatherDuration == 0) weatherType = weatherTypeTarget;
    }
    weatherPower = weatherType == 0 ? 0 : std::max(0, static_cast<int>(std::lround(weatherMax / 4.0)) - 1);
}

void Game::resetWeatherSprites() {
    // Fresh Spriteset_Weather: 40 hidden sprites at (0, 0) with opacity 0.
    weatherSpriteType = 0;
    weatherSpriteMax = 0.0;
    weatherSpriteOx = weatherSpriteOy = 0;
    for (int i = 0; i <= 40; ++i) {
        weatherSpriteX[i] = 0;
        weatherSpriteY[i] = 0;
        weatherSpriteOpacity[i] = 0;
    }
}

void Game::updateWeatherSprites() {
    // Spriteset_Map#update_weather + Spriteset_Weather#update. The particle
    // positions are visual only, but each respawn calls Kernel#rand so the
    // shared Ruby 1.8 RNG stream must consume the same values.
    if (weatherType != weatherSpriteType) weatherSpriteType = weatherType;
    weatherSpriteMax = std::max(0.0, std::min(weatherMax, 40.0));
    weatherSpriteOx = displayX / 8;
    weatherSpriteOy = displayY / 8;
    if (weatherSpriteType == 0) return;
    int count = std::max(0, std::min(40, static_cast<int>(std::floor(weatherSpriteMax))));
    for (int i = 1; i <= count; ++i) {
        if (weatherSpriteType == 1) {
            weatherSpriteX[i] -= 2;
            weatherSpriteY[i] += 16;
            weatherSpriteOpacity[i] -= 8;
        } else if (weatherSpriteType == 2) {
            weatherSpriteX[i] -= 8;
            weatherSpriteY[i] += 16;
            weatherSpriteOpacity[i] -= 12;
        } else if (weatherSpriteType == 3) {
            weatherSpriteX[i] -= 2;
            weatherSpriteY[i] += 8;
            weatherSpriteOpacity[i] -= 8;
        }
        if (weatherSpriteOpacity[i] < 64) {
            weatherSpriteX[i] = rubyRandInt(800) - 100 + weatherSpriteOx;
            weatherSpriteY[i] = rubyRandInt(600) - 200 + weatherSpriteOy;
            weatherSpriteOpacity[i] = 255;
        }
    }
}

void Game::updateAnimations() {
    auto startFor = [&](int target, int id) {
        const rpg::Animation *a = db.animation(id);
        if (!a || a->frames.empty()) return;
        ActiveAnimation *slot = nullptr;
        for (ActiveAnimation &aa : animations) {
            if (aa.target == target) {
                slot = &aa;
                break;
            }
        }
        if (!slot) {
            animations.push_back(ActiveAnimation{});
            slot = &animations.back();
        }
        slot->animationId = id;
        slot->target = target;
        slot->duration = a->frameMax * 4 + 1;
        slot->frameIndex = -1;
    };
    if (playerAnimationId) {
        int id = playerAnimationId;
        playerAnimationId = 0;
        startFor(0, id);
    }
    for (RuntimeEvent &ev : events) {
        if (!ev.animationId) continue;
        int id = ev.animationId;
        ev.animationId = 0;
        startFor(ev.data->id, id);
    }
    // Sprite_Character#update_animation: the animation runs frameMax * 4 + 1
    // frames and changes cell frame every 4 frames.
    for (size_t i = 0; i < animations.size();) {
        ActiveAnimation &aa = animations[i];
        const rpg::Animation *a = db.animation(aa.animationId);
        RuntimeEvent *target = aa.target > 0 ? eventById(aa.target) : nullptr;
        if (!a || a->frames.empty() || (aa.target > 0 && (!target || target->erased))) {
            animations.erase(animations.begin() + i);
            continue;
        }
        --aa.duration;
        if (aa.duration % 4 == 0) {
            if (aa.duration <= 0) {
                animations.erase(animations.begin() + i);
                continue;
            }
            int frameMax = std::max(1, a->frameMax);
            int frame = frameMax - (aa.duration + 3) / 4;
            frame = std::max(0, std::min(frame, static_cast<int>(a->frames.size()) - 1));
            aa.frameIndex = frame;
            for (const rpg::Animation::Timing &tm : a->timings) {
                if (tm.frame == frame && !tm.se.empty()) playSound("SE", tm.se, false);
            }
        }
        ++i;
    }
}

// ---------------------------------------------------------------------------
// Movement checks and names
// ---------------------------------------------------------------------------
bool Game::playerMovable() const {
    if (playerMoving()) return false;
    if (playerMv.routeForcing) return false;
    if (messageOpen()) return false;
    return true;
}

bool Game::playerDashing() const {
    if (playerMv.routeForcing) return false;
    if (map && map->disableDashing) return false;
    return buttonHeld(kVxButtonA);
}

void Game::consumeEncounterRng() {
    if (mapId == 0 || !map) return;
    int n = std::max(1, map->encounterStep);
    (void)(rubyRandInt(n) + rubyRandInt(n) + 1);
}

bool Game::canWalk(int x, int y) const {
    if (!map || x < 0 || y < 0 || x >= map->width || y >= map->height) return false;
    for (const RuntimeEvent &ev : events) {
        if (ev.erased || !ev.page || ev.through) continue;
        if (ev.x == x && ev.y == y && ev.priorityType >= 1) return false;
    }
    return passable(x, y, 1);
}

std::string Game::actorName(int id) const {
    if (id == 1) return playerName.empty() ? "Colin" : playerName;
    const rpg::Actor *a = db.actor(id);
    return a ? a->name : "";
}

void Game::setPlayerName(const std::string &name) {
    std::string value = trimText(name);
    if (value.empty()) value = "Colin";
    playerName = value;
    if (db.actors.size() > 1) db.actors[1].name = playerName;
}

// ---------------------------------------------------------------------------
// Achievements (SteamUserStatsLite replacement) and Save+ file manager
// ---------------------------------------------------------------------------
static uint64_t saveChecksum(const char *data, size_t size) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < size; ++i) {
        hash ^= static_cast<unsigned char>(data[i]);
        hash *= 1099511628211ull;
    }
    return hash;
}

static bool hasPrefix(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

static int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool readFileBytes(const std::string &path, std::string &data) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

// Checks the save header, required lines and the checksum/trailer that new
// saves write. Saves from older builds have no format, checksum or end lines
// and stay readable when they contain the fields every version wrote.
static bool validateCsaveData(const std::string &data, std::string &error) {
    if (data.empty()) {
        error = "empty save file";
        return false;
    }
    enum Seen : unsigned {
        kMetaMapId = 1u << 0,
        kMetaMapName = 1u << 1,
        kMetaPlaytime = 1u << 2,
        kMetaGold = 1u << 3,
        kMetaScreenshot = 1u << 4,
        kStatePlayer = 1u << 5,
        kStateGraphic = 1u << 6,
        kStateThrough = 1u << 7,
        kStateSteps = 1u << 8,
        kStateFrame = 1u << 9,
        kStateGold = 1u << 10,
        kStateBgm = 1u << 11,
        kStateBgs = 1u << 12,
        kStateParty = 1u << 13,
    };
    const unsigned kLegacyRequired = kMetaMapId | kMetaMapName | kMetaPlaytime |
                                     kMetaGold | kMetaScreenshot | kStatePlayer |
                                     kStateGraphic | kStateThrough | kStateSteps |
                                     kStateFrame | kStateGold | kStateBgm | kStateBgs |
                                     kStateParty;
    unsigned seen = 0;
    bool hasState = false;
    bool newFormat = false;
    std::string_view firstLine, secondLine, previousLine, lastLine;
    size_t previousOffset = 0;
    size_t lastOffset = 0;
    size_t pos = 0;
    size_t lineIndex = 0;
    while (pos < data.size()) {
        size_t newline = data.find('\n', pos);
        size_t end = newline == std::string::npos ? data.size() : newline;
        size_t length = end - pos;
        if (length > 0 && data[end - 1] == '\r') --length;
        std::string_view text(data.data() + pos, length);
        if (lineIndex == 0) {
            firstLine = text;
        } else if (lineIndex == 1) {
            secondLine = text;
            if (hasPrefix(text, "format ")) newFormat = true;
        }
        if (text == "-- state --") {
            hasState = true;
        } else {
            if (hasPrefix(text, "checksum ") || text == "-- end --") newFormat = true;
            if (hasState) {
                if (hasPrefix(text, "player ")) seen |= kStatePlayer;
                else if (hasPrefix(text, "graphic ")) seen |= kStateGraphic;
                else if (hasPrefix(text, "player_through ")) seen |= kStateThrough;
                else if (hasPrefix(text, "steps ")) seen |= kStateSteps;
                else if (hasPrefix(text, "frame_count ")) seen |= kStateFrame;
                else if (hasPrefix(text, "gold ")) seen |= kStateGold;
                else if (hasPrefix(text, "bgm ")) seen |= kStateBgm;
                else if (hasPrefix(text, "bgs ")) seen |= kStateBgs;
                else if (hasPrefix(text, "party ")) seen |= kStateParty;
            } else {
                if (hasPrefix(text, "map_id ")) seen |= kMetaMapId;
                else if (hasPrefix(text, "map_name ")) seen |= kMetaMapName;
                else if (hasPrefix(text, "playtime ")) seen |= kMetaPlaytime;
                else if (hasPrefix(text, "gold ")) seen |= kMetaGold;
                else if (hasPrefix(text, "screenshot ")) seen |= kMetaScreenshot;
            }
        }
        previousLine = lastLine;
        previousOffset = lastOffset;
        lastLine = text;
        lastOffset = pos;
        ++lineIndex;
        if (newline == std::string::npos) break;
        pos = newline + 1;
    }
    if (firstLine != "CHANGED_SAVE 1") {
        error = "not a Changed native save file";
        return false;
    }
    if (!hasState) {
        error = "save file has no state";
        return false;
    }
    if (newFormat) {
        if (secondLine != "format 2" && secondLine != "format 3") {
            error = "save file has a bad format marker";
            return false;
        }
        if (lastLine != "-- end --") {
            error = "save file is incomplete";
            return false;
        }
        bool hexOkay = previousLine.size() == 25 && hasPrefix(previousLine, "checksum ");
        uint64_t expected = 0;
        if (hexOkay) {
            for (size_t i = 9; i < previousLine.size(); ++i) {
                int digit = hexDigit(previousLine[i]);
                if (digit < 0) {
                    hexOkay = false;
                    break;
                }
                expected = (expected << 4) | static_cast<uint64_t>(digit);
            }
        }
        if (!hexOkay) {
            error = "save file checksum is missing";
            return false;
        }
        if (saveChecksum(data.data(), previousOffset) != expected) {
            error = "save file checksum mismatch";
            return false;
        }
        return true;
    }

    // Legacy saves always wrote these metadata and state lines, from the first
    // .csave version onward. Optional lists may be absent when empty.
    if ((seen & kLegacyRequired) != kLegacyRequired) {
        error = "save file is incomplete";
        return false;
    }
    return true;
}

static bool readCsaveFile(const std::string &path, std::string &data, std::string &error) {
    if (!readFileBytes(path, data)) {
        error = "cannot read " + path;
        return false;
    }
    return validateCsaveData(data, error);
}

// Reads and validates the main .csave, or its .bak1 backup when the main file
// is missing or corrupt.
static bool loadCsaveWithBackup(const std::string &primary, std::string &data, std::string &error) {
    std::string primaryError;
    if (readCsaveFile(primary, data, primaryError)) return true;
    std::string backup = primary + ".bak1";
    std::error_code ec;
    if (std::filesystem::is_regular_file(backup, ec)) {
        std::string backupData, backupError;
        if (readCsaveFile(backup, backupData, backupError)) {
            data = std::move(backupData);
            return true;
        }
        error = backupError;
        return false;
    }
    error = primaryError;
    return false;
}

std::string Game::achievementsPath() const { return saveDir + "/achievements.txt"; }

void Game::loadAchievements() {
    achievements.clear();
    std::ifstream in(achievementsPath(), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty()) achievements[line] = true;
    }
}

void Game::saveAchievements() {
    std::error_code ec;
    std::filesystem::create_directories(saveDir, ec);
    std::string data;
    for (const auto &kv : achievements)
        if (kv.second) data += kv.first + "\n";
    std::string error;
    platform::writeFileAtomic(achievementsPath(), data, error);
}

bool Game::unlockAchievement(const std::string &id) {
    if (id.empty() || achievements[id]) return false;
    achievements[id] = true;
    saveAchievements();
    return true;
}

bool Game::achievementUnlocked(const std::string &id) const {
    auto it = achievements.find(id);
    return it != achievements.end() && it->second;
}

static void removeSaveBackups(const std::string &path) {
    std::error_code ec;
    for (int i = 1; i <= 3; ++i)
        std::filesystem::remove(path + ".bak" + std::to_string(i), ec);
}

void Game::backupSaveFile(const std::string &path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return;
    for (int i = 3; i >= 2; --i) {
        std::string from = path + ".bak" + std::to_string(i - 1);
        std::string to = path + ".bak" + std::to_string(i);
        if (!std::filesystem::is_regular_file(from, ec)) continue;
        std::string copyError;
        platform::copyFileAtomic(from, to, copyError);
    }
    std::string copyError;
    platform::copyFileAtomic(path, path + ".bak1", copyError);
}

bool Game::copySaveSlot(int from, int to, bool moveSource, std::string &error) {
    if (from < 0 || from >= kSaveSlots || to < 0 || to >= kSaveSlots) {
        error = "save slot out of range";
        return false;
    }
    if (from == to) return true;
    invalidateSaveCount();
    saveInfoCache_.erase(from);
    saveInfoCache_.erase(to);
    std::error_code ec;
    std::string src = existingSavePath(from);
    if (src.empty()) {
        error = "no save file in slot " + std::to_string(from + 1);
        return false;
    }
    bool isCsave = src.size() >= 6 && src.compare(src.size() - 6, 6, ".csave") == 0;
    std::string saveData;
    if (isCsave && !loadCsaveWithBackup(src, saveData, error)) return false;
    std::filesystem::create_directories(saveDir, ec);
    const std::string targetCsave = savePath(to), targetRv = rvdataPath(to);
    const std::string targetPng = screenshotPath(to);
    auto backupExisting = [&](const std::string &path, bool csave) {
        std::error_code bec;
        if (std::filesystem::is_regular_file(path, bec)) {
            if (!csave) {
                backupSaveFile(path);
                return;
            }
            std::string data, verifyError;
            if (readCsaveFile(path, data, verifyError)) backupSaveFile(path);
        } else {
            removeSaveBackups(path);
        }
    };
    backupExisting(targetCsave, true);
    backupExisting(targetRv, false);
    std::string dst = isCsave ? targetCsave : targetRv;
    std::string copyError;
    bool copied = isCsave ? platform::writeFileAtomic(dst, saveData, copyError)
                          : platform::copyFileAtomic(src, dst, copyError);
    if (!copied) {
        error = "cannot copy save: " + copyError;
        return false;
    }
    std::error_code removeEc;
    if (isCsave) {
        std::filesystem::remove(targetRv, removeEc);
        std::string srcPng = screenshotPath(from);
        if (std::filesystem::is_regular_file(srcPng, ec)) {
            std::string pngError;
            platform::copyFileAtomic(srcPng, targetPng, pngError);
        } else {
            std::filesystem::remove(targetPng, removeEc);
        }
    } else {
        std::filesystem::remove(targetCsave, removeEc);
        std::filesystem::remove(targetPng, removeEc);
    }
    if (moveSource) {
        std::error_code csaveEc, rvEc, pngEc;
        std::filesystem::remove(savePath(from), csaveEc);
        std::filesystem::remove(rvdataPath(from), rvEc);
        std::filesystem::remove(screenshotPath(from), pngEc);
        if (csaveEc || rvEc) {
            error = "cannot remove source save: " + (csaveEc ? csaveEc.message() : rvEc.message());
            return false;
        }
        removeSaveBackups(savePath(from));
        removeSaveBackups(rvdataPath(from));
    }
    return true;
}

bool Game::deleteSaveSlot(int slot, std::string &error) {
    if (slot < 0 || slot >= kSaveSlots) {
        error = "save slot out of range";
        return false;
    }
    invalidateSaveCount();
    saveInfoCache_.erase(slot);
    std::error_code csaveEc, rvEc, pngEc;
    bool removed = std::filesystem::remove(savePath(slot), csaveEc);
    removed = std::filesystem::remove(rvdataPath(slot), rvEc) || removed;
    if (csaveEc || rvEc) {
        error = "cannot delete save: " + (csaveEc ? csaveEc.message() : rvEc.message());
        return false;
    }
    if (std::filesystem::remove(screenshotPath(slot), pngEc)) removed = true;
    removeSaveBackups(savePath(slot));
    removeSaveBackups(rvdataPath(slot));
    if (!removed) {
        error = "no save file in slot " + std::to_string(slot + 1);
        return false;
    }
    return true;
}

bool Game::convertSaveSlot(int slot, std::string &error) {
    if (slot < 0 || slot >= kSaveSlots) {
        error = "save slot out of range";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(rvdataPath(slot), ec)) {
        error = "no original save in slot " + std::to_string(slot + 1);
        return false;
    }
    saveInfoCache_.erase(slot);
    SaveSlotInfo info;
    if (!loadRvdataSave(slot, true, &info, error)) return false;
    int keepCount = saveCount;
    saveCount = keepCount - 1;   // saveGame increments it; keep the saved count
    if (!saveGame(slot, error)) {
        saveCount = keepCount;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Save files (Phase 4)
// ---------------------------------------------------------------------------
std::string Game::savePath(int slot) const {
    return saveDir + "/Save" + std::to_string(slot + 1) + ".csave";
}

std::string Game::rvdataPath(int slot) const {
    return saveDir + "/Save" + std::to_string(slot + 1) + ".rvdata";
}

std::string Game::existingSavePath(int slot) const {
    std::error_code ec;
    std::string csave = savePath(slot);
    if (std::filesystem::is_regular_file(csave, ec)) return csave;
    std::string rv = rvdataPath(slot);
    if (std::filesystem::is_regular_file(rv, ec)) return rv;
    return "";
}

std::string Game::screenshotPath(int slot) const {
    return saveDir + "/Save" + std::to_string(slot + 1) + ".png";
}

bool Game::slotExists(int slot) const {
    if (slot < 0 || slot >= kSaveSlots) return false;
    return !existingSavePath(slot).empty();
}

int Game::countSaves() const {
    std::error_code ec;
    const bool dirExists = !saveDir.empty() && std::filesystem::is_directory(saveDir, ec);
    std::filesystem::file_time_type dirMtime{};
    bool mtimeOk = false;
    if (dirExists) {
        dirMtime = std::filesystem::last_write_time(saveDir, ec);
        mtimeOk = !ec;
    }
    if (saveCountCacheValid_ && saveCountDir_ == saveDir &&
        saveCountDirExists_ == dirExists &&
        (!dirExists || (mtimeOk && saveCountDirMtime_ == dirMtime))) {
        return saveCountCached_;
    }
    int n = 0;
    for (int i = 0; i < kSaveSlots; ++i)
        if (slotExists(i)) ++n;
    // Cache only when the folder state can be checked cheaply next time. If
    // last_write_time failed, leave the cache invalid and scan again.
    saveCountCacheValid_ = !dirExists || mtimeOk;
    saveCountDir_ = saveDir;
    saveCountDirExists_ = dirExists;
    saveCountDirMtime_ = dirMtime;
    saveCountCached_ = n;
    return n;
}

int Game::latestSaveSlot(bool forSaving) const {
    int latest = -1;
    std::filesystem::file_time_type latestTime{};
    for (int i = 0; i < kSaveSlots; ++i) {
        std::string path = existingSavePath(i);
        if (path.empty()) continue;
        std::error_code ec;
        auto t = std::filesystem::last_write_time(path, ec);
        if (ec) continue;
        if (latest < 0 || t > latestTime) {
            latest = i;
            latestTime = t;
        }
    }
    if (latest < 0) return 0;
    // The game's save script suggests the next empty slot after the newest.
    if (forSaving && latest + 1 < kSaveSlots && !slotExists(latest + 1)) return latest + 1;
    return latest;
}

// True when `path` is a regular file; on success sets its size and write time.
static bool readFileStamp(const std::string &path, std::uintmax_t &size,
                          std::filesystem::file_time_type &mtime) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return false;
    size = std::filesystem::file_size(path, ec);
    if (ec) return false;
    mtime = std::filesystem::last_write_time(path, ec);
    return !ec;
}

// Reads the save-list fields from the header of a validated .csave file.
static void parseCsaveInfo(const std::string &data, const std::string &shotPath,
                           Game::SaveSlotInfo &info) {
    std::istringstream in(data);
    std::string line;
    std::getline(in, line);   // Header was checked by validation.
    bool shot = false;
    while (std::getline(in, line)) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "-- state --") break;
        std::string key, value;
        if (!saveLine(line, key, value)) continue;
        std::istringstream vs(value);
        if (key == "playtime") vs >> info.playtimeSec;
        else if (key == "gold") vs >> info.gold;
        else if (key == "map_name") info.mapName = saveUnescape(value);
        else if (key == "party_char") {
            std::string sheet;
            int index = 0;
            vs >> sheet >> index;
            info.partyChars.emplace_back(saveUnescape(sheet), index);
        } else if (key == "screenshot") {
            int flag = 0;
            vs >> flag;
            shot = flag != 0;
        }
    }
    info.exists = true;
    std::error_code ec;
    if (shot && std::filesystem::is_regular_file(shotPath, ec)) info.screenshot = shotPath;
}

bool Game::readSaveInfo(int slot, SaveSlotInfo &info) {
    info = SaveSlotInfo{};
    info.slot = slot;
    if (slot < 0 || slot >= kSaveSlots) return false;
    std::error_code ec;
    const std::string primary = savePath(slot);
    const bool isCsave = std::filesystem::is_regular_file(primary, ec);
    const std::string source = isCsave ? primary : rvdataPath(slot);
    std::uintmax_t size = 0;
    std::filesystem::file_time_type mtime{};
    if (!readFileStamp(source, size, mtime)) {
        saveInfoCache_.erase(slot);
        return false;
    }
    // A cache hit only needs the file stats instead of parsing the save (and,
    // for an original .rvdata save, decoding its bitmap) on every cursor move.
    auto cached = saveInfoCache_.find(slot);
    if (cached != saveInfoCache_.end() && cached->second.source == source &&
        cached->second.size == size && cached->second.mtime == mtime) {
        const SaveInfoCacheEntry &entry = cached->second;
        bool same = false;
        if (entry.info.screenshot.empty()) {
            // An original save's thumbnail comes from its bitmap when read.
            // For a .csave, only keep the empty path while no PNG exists.
            same = !isCsave || !std::filesystem::is_regular_file(screenshotPath(slot), ec);
        } else {
            std::uintmax_t shotSize = 0;
            std::filesystem::file_time_type shotMtime{};
            same = readFileStamp(entry.info.screenshot, shotSize, shotMtime) &&
                   shotSize == entry.screenshotSize && shotMtime == entry.screenshotMtime;
        }
        if (same) {
            info = entry.info;
            return true;
        }
    }
    info = SaveSlotInfo{};
    info.slot = slot;
    bool ok = false;
    if (isCsave) {
        std::string data, verifyError;
        ok = loadCsaveWithBackup(primary, data, verifyError);
        if (ok) parseCsaveInfo(data, screenshotPath(slot), info);
    } else {
        std::string error;
        ok = loadRvdataSave(slot, false, &info, error);
    }
    if (!ok) {
        saveInfoCache_.erase(slot);
        return false;
    }
    std::uintmax_t shotSize = 0;
    std::filesystem::file_time_type shotMtime{};
    if (!info.screenshot.empty()) readFileStamp(info.screenshot, shotSize, shotMtime);
    saveInfoCache_[slot] = SaveInfoCacheEntry{source, size, mtime, shotSize, shotMtime, info};
    return true;
}

void Game::applyMapAudio(const rpg::AudioRef &bgm, const rpg::AudioRef &bgs) {
    stopSound("BGM");
    stopSound("BGS");
    // Like RPG::BGM#play / RPG::BGS#play: an empty name stops the channel and
    // stores the request's volume/pitch in the saved track object.
    playSound("BGM", bgm, true);
    playSound("BGS", bgs, true);
}

bool Game::saveGame(int slot, std::string &error) {
    if (slot < 0 || slot >= kSaveSlots) {
        error = "save slot out of range";
        return false;
    }
    invalidateSaveCount();
    std::error_code ec;
    std::filesystem::create_directories(saveDir, ec);
    if (ec && !std::filesystem::is_directory(saveDir, ec)) {
        error = "cannot create save folder: " + saveDir;
        return false;
    }
    const std::string path = savePath(slot);
    auto boolBit = [](bool b) { return b ? 1 : 0; };
    std::string mapName = map ? map->displayName : "";
    if (mapName.empty()) {
        auto it = db.mapInfos.find(mapId);
        if (it != db.mapInfos.end()) mapName = it->second.name;
    }
    // Scene_Save#do_save increments Game_System#save_count before writing.
    int previousSaveCount = saveCount;
    ++saveCount;
    std::ostringstream out;
    out << "CHANGED_SAVE 1\n";
    out << "format 3\n";
    out << "map_id " << mapId << "\n";
    out << "map_name " << saveEscape(mapName) << "\n";
    out << "playtime " << frameCount / 60 << "\n";
    out << "gold " << gold << "\n";
    for (int id : party) {
        if (const rpg::Actor *a = db.actor(id)) {
            std::string sheet = a->characterName;
            if (sheet.empty() && id == 1) sheet = "01";
            out << "party_char " << saveEscape(sheet) << " " << a->characterIndex << "\n";
        }
    }
    bool shot = std::filesystem::is_regular_file(screenshotPath(slot), ec);
    out << "screenshot " << boolBit(shot) << "\n";
    out << "-- state --\n";
    out << "version_id " << db.system.versionId << "\n";
    for (size_t i = 1; i < db.actors.size(); ++i) {
        const rpg::Actor &a = db.actors[i];
        out << "actor_name " << i << " " << saveEscape(actorName(static_cast<int>(i))) << "\n";
        out << "actor_graphic " << i << " " << saveEscape(a.characterName) << " " << a.characterIndex << "\n";
    }
    out << "player " << mapId << " " << playerX << " " << playerY << " " << playerDir << "\n";
    // Keep the running map interpreter, like $game_map in an original save.
    // A save made at a save prompt then resumes the event after loading.
    if (mapInterp.running && mapInterp.originalEventId > 0) {
        out << "interp " << mapInterp.originalEventId << " " << mapInterp.originalMapId << " "
            << mapInterp.eventId << " " << mapInterp.index << " " << mapInterp.waitCount << " "
            << mapInterp.pageIndex << "\n";
        out << "interp_flags " << boolBit(mapInterp.cantSpeedUp) << " "
            << boolBit(mapInterp.cantSpeedDown) << "\n";
        for (const auto &kv : mapInterp.branch)
            out << "interp_branch " << kv.first << " " << kv.second << "\n";
    }
    out << "graphic " << boolBit(playerMv.hasGraphic) << " " << playerMv.graphicIndex
        << " " << saveEscape(playerMv.graphicName) << "\n";
    out << "player_mv " << playerMv.realX << " " << playerMv.realY << " " << playerMv.pattern
        << " " << playerMv.originalPattern << " " << playerMv.animeCount << " " << playerMv.stopCount
        << " " << playerMv.waitCount << " " << playerMv.jumpCount << " " << playerMv.jumpPeak
        << " " << boolBit(playerMv.moveFailed) << " " << playerMv.moveSpeed << " "
        << playerMv.moveFrequency << " " << playerMv.moveType << " " << boolBit(playerMv.walkAnime)
        << " " << boolBit(playerMv.stepAnime) << " " << boolBit(playerMv.directionFix) << " "
        << boolBit(playerMv.transparent) << " " << playerMv.opacity << " " << playerMv.blendType
        << "\n";
    out << "camera " << displayX << " " << displayY << " " << parallaxX << " " << parallaxY << "\n";
    out << "player_through " << boolBit(playerThrough) << "\n";
    out << "player_name " << saveEscape(playerName) << "\n";
    out << "steps " << steps << "\n";
    out << "frame_count " << frameCount << "\n";
    out << "gold " << gold << "\n";
    out << "bgm " << saveEscape(currentBgm) << "\n";
    out << "bgs " << saveEscape(currentBgs) << "\n";
    out << "bgm_audio " << bgmVolume << " " << bgmPitch << "\n";
    out << "bgs_audio " << bgsVolume << " " << bgsPitch << "\n";
    for (const RuntimeEvent &ev : events) {
        if (!ev.data) continue;
        out << "event " << ev.data->id << " " << ev.x << " " << ev.y << " " << ev.dir << " "
            << ev.mv.realX << " " << ev.mv.realY << " " << ev.mv.pattern << " "
            << ev.mv.originalPattern << " " << ev.mv.animeCount << " " << ev.mv.stopCount << " "
            << ev.mv.waitCount << " " << ev.mv.jumpCount << " " << ev.mv.jumpPeak << " "
            << boolBit(ev.mv.moveFailed) << " " << ev.mv.moveSpeed << " " << ev.mv.moveFrequency
            << " " << ev.mv.moveType << " " << boolBit(ev.mv.walkAnime) << " "
            << boolBit(ev.mv.stepAnime) << " " << boolBit(ev.mv.directionFix) << " "
            << boolBit(ev.mv.transparent) << " " << ev.mv.opacity << " " << ev.mv.blendType << " "
            << ev.pageIndex << " " << boolBit(ev.erased) << " " << boolBit(ev.through) << " "
            << ev.tileId << " " << ev.priorityType << " " << ev.trigger << " "
            << boolBit(ev.locked) << " " << boolBit(ev.mv.hasGraphic) << " " << ev.mv.graphicIndex
            << " " << saveEscape(ev.mv.graphicName) << "\n";
    }
    for (int id : party) out << "party " << id << "\n";
    for (size_t i = 0; i < switches.size(); ++i)
        if (switches[i]) out << "switch " << i << "\n";
    for (size_t i = 0; i < variables.size(); ++i)
        if (variables[i] != 0) out << "variable " << i << " " << variables[i] << "\n";
    for (const auto &kv : selfSwitches)
        if (kv.second) out << "self " << saveEscape(kv.first) << "\n";
    out << "save_count " << saveCount << "\n";
    std::string body = out.str();
    char checksumText[32];
    std::snprintf(checksumText, sizeof checksumText, "%016llx",
                  static_cast<unsigned long long>(saveChecksum(body.data(), body.size())));
    body += "checksum ";
    body += checksumText;
    body += "\n-- end --\n";
    // Keep the previous valid save as .bak1. Do not rotate a corrupt primary
    // over a good backup; the new save will replace it atomically below.
    std::string verifyError, previousData;
    if (std::filesystem::is_regular_file(path, ec)) {
        if (readCsaveFile(path, previousData, verifyError)) backupSaveFile(path);
    } else {
        removeSaveBackups(path);
    }
    if (!platform::writeFileAtomic(path, body, error)) {
        saveCount = previousSaveCount;
        return false;
    }
    saveInfoCache_.erase(slot);
    return true;
}

bool Game::loadGame(int slot, std::string &error) {
    if (!slotExists(slot)) {
        error = "no save file in slot " + std::to_string(slot + 1);
        return false;
    }
    std::error_code ec;
    std::string primary = savePath(slot);
    if (!std::filesystem::is_regular_file(primary, ec))
        return loadRvdataSave(slot, true, nullptr, error);
    std::string data, verifyError;
    if (!loadCsaveWithBackup(primary, data, verifyError)) {
        error = verifyError;
        return false;
    }
    std::istringstream in(data);
    std::string line;
    std::getline(in, line);   // Header was checked by validation.
    int saveFormat = 1;
    if (std::getline(in, line)) {
        // First .csave files have map_id here instead of a format marker.
        // The state's player line carries the map id; this line is not needed.
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("format ", 0) == 0) saveFormat = std::atoi(line.c_str() + 7);
    }
    bool state = false;
    std::vector<bool> sw(switches.size(), false);
    std::vector<long long> vars(variables.size(), 0);
    std::map<std::string, bool> selfs;
    std::vector<int> newParty;
    int newGold = 0, newSteps = 0, newFrame = 0, newSaveCount = 0;
    std::string newBgm, newBgs;
    int pMap = mapId ? mapId : db.system.startMapId, px = 0, py = 0, pDir = 2;
    bool mvGraphic = false, pThrough = false;
    std::string mvGraphicName;
    std::string newPlayerName;
    bool hasPlayerName = false;
    int mvGraphicIndex = 0;
    int interpOrigEv = 0, interpOrigMap = 0, interpEv = 0, interpIndex = 0, interpWait = 0;
    int interpPage = -1;
    int interpCantUp = 0, interpCantDown = 0;
    bool hasInterpFlags = false;
    std::map<int, int> savedBranch;
    struct SavedEventState {
        int x = 0, y = 0, dir = 2, realX = 0, realY = 0, pattern = 1, originalPattern = 1;
        double animeCount = 0.0;
        int stopCount = 0, waitCount = 0, jumpCount = 0, jumpPeak = 0, moveSpeed = 4;
        int moveFrequency = 6, moveType = 0, opacity = 255, blendType = 0;
        bool moveFailed = false, walkAnime = true, stepAnime = false, directionFix = false;
        bool transparent = false;
        int pageIndex = -1, erased = 0, through = 0, tileId = 0, priorityType = 1, trigger = 0;
        int locked = 0, hasGraphic = 0, graphicIndex = 0;
        std::string graphicName;
    };
    std::map<int, SavedEventState> savedEvents;
    bool hasPlayerMv = false;
    MoveState savedMv;
    int savedBgmVolume = 100, savedBgmPitch = 100, savedBgsVolume = 100, savedBgsPitch = 100;
    bool hasCamera = false;
    int savedCamX = 0, savedCamY = 0, savedParallaxX = 0, savedParallaxY = 0;
    int savedVersion = -1;
    std::map<int, std::string> savedNames, savedSheets;
    std::map<int, int> savedCharIndex;
    while (std::getline(in, line)) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (!state) {
            if (line == "-- state --") state = true;
            continue;
        }
        std::string key, value;
        if (!saveLine(line, key, value)) continue;
        std::istringstream vs(value);
        if (key == "player") {
            vs >> pMap >> px >> py >> pDir;
        } else if (key == "graphic") {
            int has = 0;
            vs >> has >> mvGraphicIndex;
            mvGraphic = has != 0;
            std::string rest;
            std::getline(vs, rest);
            if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
            mvGraphicName = saveUnescape(rest);
        } else if (key == "player_through") {
            int b = 0; vs >> b; pThrough = b != 0;
        } else if (key == "player_name") {
            newPlayerName = saveUnescape(value);
            hasPlayerName = true;
        } else if (key == "version_id") {
            vs >> savedVersion;
        } else if (key == "interp") {
            vs >> interpOrigEv >> interpOrigMap >> interpEv >> interpIndex >> interpWait;
            if (!(vs >> interpPage)) interpPage = -1;
        } else if (key == "interp_flags") {
            vs >> interpCantUp >> interpCantDown;
            hasInterpFlags = true;
        } else if (key == "interp_branch") {
            int indent = 0, value = 0;
            if (vs >> indent >> value) savedBranch[indent] = value;
        } else if (key == "player_mv") {
            int failed = 0, walk = 1, step = 0, dirFix = 0, trans = 0;
            if (vs >> savedMv.realX >> savedMv.realY >> savedMv.pattern >> savedMv.originalPattern >>
                savedMv.animeCount >> savedMv.stopCount >> savedMv.waitCount >> savedMv.jumpCount >>
                savedMv.jumpPeak >> failed >> savedMv.moveSpeed >> savedMv.moveFrequency >>
                savedMv.moveType >> walk >> step >> dirFix >> trans >> savedMv.opacity >>
                savedMv.blendType) {
                savedMv.moveFailed = failed != 0;
                savedMv.walkAnime = walk != 0;
                savedMv.stepAnime = step != 0;
                savedMv.directionFix = dirFix != 0;
                savedMv.transparent = trans != 0;
                hasPlayerMv = true;
            }
        } else if (key == "camera") {
            vs >> savedCamX >> savedCamY >> savedParallaxX >> savedParallaxY;
            hasCamera = true;
        } else if (key == "bgm_audio") {
            vs >> savedBgmVolume >> savedBgmPitch;
        } else if (key == "bgs_audio") {
            vs >> savedBgsVolume >> savedBgsPitch;
        } else if (key == "event") {
            SavedEventState es;
            int id = 0, failed = 0, walk = 1, step = 0, dirFix = 0, trans = 0, hasG = 0;
            if (vs >> id >> es.x >> es.y >> es.dir >> es.realX >> es.realY >> es.pattern >>
                es.originalPattern >> es.animeCount >> es.stopCount >> es.waitCount >> es.jumpCount >>
                es.jumpPeak >> failed >> es.moveSpeed >> es.moveFrequency >> es.moveType >> walk >>
                step >> dirFix >> trans >> es.opacity >> es.blendType >> es.pageIndex >> es.erased >>
                es.through >> es.tileId >> es.priorityType >> es.trigger >> es.locked >> hasG >>
                es.graphicIndex) {
                es.moveFailed = failed != 0;
                es.walkAnime = walk != 0;
                es.stepAnime = step != 0;
                es.directionFix = dirFix != 0;
                es.transparent = trans != 0;
                es.hasGraphic = hasG;
                std::string rest;
                std::getline(vs, rest);
                if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
                es.graphicName = saveUnescape(rest);
                if (id > 0) savedEvents[id] = es;
            }
        } else if (key == "steps") {
            vs >> newSteps;
        } else if (key == "save_count") {
            vs >> newSaveCount;
        } else if (key == "frame_count") {
            vs >> newFrame;
        } else if (key == "gold") {
            vs >> newGold;
        } else if (key == "bgm") {
            newBgm = saveUnescape(value);
        } else if (key == "bgs") {
            newBgs = saveUnescape(value);
        } else if (key == "party") {
            int id = 0; if (vs >> id) newParty.push_back(id);
        } else if (key == "switch") {
            size_t id = 0;
            if (vs >> id) {
                if (id >= sw.size()) sw.resize(id + 1, false);
                sw[id] = true;
            }
        } else if (key == "variable") {
            size_t id = 0;
            long long val = 0;
            if (vs >> id >> val) {
                if (id >= vars.size()) vars.resize(id + 1, 0);
                vars[id] = val;
            }
        } else if (key == "self") {
            selfs[saveUnescape(value)] = true;
        } else if (key == "actor_name") {
            int id = 0;
            vs >> id;
            std::string rest;
            std::getline(vs, rest);
            if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
            savedNames[id] = saveUnescape(rest);
        } else if (key == "actor_graphic") {
            int id = 0;
            vs >> id;
            std::vector<std::string> tokens;
            std::string token;
            while (vs >> token) tokens.push_back(token);
            std::string sheet;
            int idx = 0;
            if (tokens.size() >= 2) {
                sheet = tokens[0];
                idx = std::atoi(tokens[1].c_str());
            } else if (tokens.size() == 1) {
                idx = std::atoi(tokens[0].c_str());
            }
            savedSheets[id] = saveUnescape(sheet);
            savedCharIndex[id] = idx;
        }
    }
    switches = std::move(sw);
    variables = std::move(vars);
    selfSwitches = std::move(selfs);
    // The chosen name is saved with the slot; loading restores it. Format 2
    // saves only stored it as actor 1's name.
    std::string loadedName = hasPlayerName ? newPlayerName : "";
    if (loadedName.empty()) {
        auto nameIt = savedNames.find(1);
        if (nameIt != savedNames.end()) loadedName = nameIt->second;
    }
    if (!loadedName.empty()) setPlayerName(loadedName);
    db.actors = defaultActors;
    for (const auto &kv : savedNames)
        if (kv.first > 0 && kv.first < static_cast<int>(db.actors.size()))
            db.actors[kv.first].name = kv.second;
    for (const auto &kv : savedSheets)
        if (kv.first > 0 && kv.first < static_cast<int>(db.actors.size())) {
            rpg::Actor &a = db.actors[kv.first];
            a.characterName = kv.second;
            a.characterIndex = savedCharIndex[kv.first];
        }
    if (db.actors.size() > 1) db.actors[1].name = playerName.empty() ? "Colin" : playerName;
    party = newParty.empty() ? db.system.partyMembers : newParty;
    gold = newGold;
    steps = newSteps;
    frameCount = newFrame;
    saveCount = newSaveCount;
    resetTransientState();
    playerThrough = pThrough;
    setupMap(pMap);
    placePlayer(px, py, pDir);
    bool versionMatches = savedVersion < 0 || savedVersion == db.system.versionId;
    if (hasPlayerMv) playerMv = savedMv;
    playerMv.hasGraphic = mvGraphic;
    playerMv.graphicName = mvGraphicName;
    playerMv.graphicIndex = mvGraphicIndex;
    // An older save resets the map (Game_Map#setup), which also discards its
    // running interpreter; do not resume the event on a version mismatch.
    if (versionMatches && interpOrigEv > 0) {
        int interpTrigger = -1;
        auto trigIt = savedEvents.find(interpOrigEv);
        if (trigIt != savedEvents.end()) interpTrigger = trigIt->second.trigger;
        resumeEventInterpreter(interpOrigEv, interpOrigMap, interpEv, interpIndex, interpWait, interpPage,
                               interpTrigger);
        if (mapInterp.running) {
            if (hasInterpFlags) {
                mapInterp.cantSpeedUp = interpCantUp != 0;
                mapInterp.cantSpeedDown = interpCantDown != 0;
            }
            for (const auto &kv : savedBranch) mapInterp.branch[kv.first] = kv.second;
        }
    }
    if (versionMatches) {
        if (hasCamera) {
            int maxX = map ? std::max(0, (map->width - 17) * 256) : 0;
            int maxY = map ? std::max(0, (map->height - 13) * 256) : 0;
            displayX = std::max(0, std::min(savedCamX, maxX));
            displayY = std::max(0, std::min(savedCamY, maxY));
            parallaxX = savedParallaxX;
            parallaxY = savedParallaxY;
        }
        for (RuntimeEvent &ev : events) {
            if (!ev.data) continue;
            auto it = savedEvents.find(ev.data->id);
            if (it == savedEvents.end()) continue;
            const SavedEventState &es = it->second;
            ev.x = es.x; ev.y = es.y; ev.dir = es.dir;
            ev.mv.realX = es.realX; ev.mv.realY = es.realY;
            ev.mv.pattern = es.pattern; ev.mv.originalPattern = es.originalPattern;
            ev.mv.animeCount = es.animeCount; ev.mv.stopCount = es.stopCount;
            ev.mv.waitCount = es.waitCount; ev.mv.jumpCount = es.jumpCount;
            ev.mv.jumpPeak = es.jumpPeak; ev.mv.moveFailed = es.moveFailed;
            ev.mv.transparent = es.transparent; ev.mv.opacity = es.opacity;
            ev.mv.blendType = es.blendType;
            ev.erased = es.erased != 0; ev.locked = es.locked != 0;
            const bool pageKnown =
                es.pageIndex >= 0 && es.pageIndex < static_cast<int>(ev.data->pages.size());
            if (pageKnown) {
                ev.pageIndex = es.pageIndex;
                ev.page = &ev.data->pages[es.pageIndex];
                ev.mv.moveSpeed = es.moveSpeed; ev.mv.moveFrequency = es.moveFrequency;
                ev.mv.moveType = es.moveType; ev.mv.walkAnime = es.walkAnime;
                ev.mv.stepAnime = es.stepAnime; ev.mv.directionFix = es.directionFix;
                ev.mv.hasGraphic = es.hasGraphic != 0;
                ev.mv.graphicIndex = es.graphicIndex; ev.mv.graphicName = es.graphicName;
                ev.through = es.through != 0;
                ev.tileId = es.tileId; ev.priorityType = es.priorityType;
                ev.trigger = es.trigger;
            } else {
                // Older .csave files had no page index: setupMap already chose
                // the page from the restored switches. Keep that page's
                // settings (saved trigger/move fields may come from an older
                // page) and record its index for newer saves.
                ev.pageIndex = ev.erased || !ev.page
                                   ? -1
                                   : static_cast<int>(ev.page - ev.data->pages.data());
            }
        }
        // A save can be made after a switch changed the page but before the
        // map refreshed (a self switch followed by a Save command). Like the
        // original Game_Map#refresh on the first update after load, move such
        // events to their current page. A running interpreter keeps the list
        // it was resumed with.
        needRefresh = true;
        refreshEvents();
    }
    rebuildEventIndex();
    // Format 2 builds kept a faded-out BGS name in the save (the old fade did
    // not clear it), so a save made in the starting room replayed the intro
    // river loop on load. Clear that stale name for older saves. Event BGS on
    // other maps stay as saved.
    if (saveFormat < 3 && pMap == db.system.startMapId && newBgs == "River") newBgs.clear();
    applyMapAudio(rpg::AudioRef{newBgm, savedBgmVolume, savedBgmPitch},
                  rpg::AudioRef{newBgs, savedBgsVolume, savedBgsPitch});
    finishLoad();
    error.clear();
    return true;
}

void Game::resetTransientState() {
    pendingScene = SceneRequest::None;
    messageBox = MessageState{};
    choiceBox = ChoiceState{};
    numberInput = NumberInputState{};
    pictures.clear();
    animations.clear();
    playerAnimationId = 0;
    tone = ScreenTone{};
    toneTarget = ScreenTone{};
    toneFrames = 0;
    flashR = flashG = flashB = 255;
    flashA = 0;
    flashFrames = 0;
    shake = 0.0;
    shakePower = shakeSpeed = 0;
    shakeFrames = 0;
    shakeDirection = 1;
    playerThrough = false;
    scrollDir = scrollRest = scrollSpeed = 0;
    weatherType = weatherPower = 0;
    weatherTypeTarget = weatherDuration = 0;
    weatherMax = weatherMaxTarget = 0.0;
    resetWeatherSprites();
    playerBalloonId = playerBalloonTimer = 0;
    transferPhase = 0;
    transferTimer = 0;
    transferNeedsSwitch = false;
    queuedTransfer = false;
    graphicsBrightness = 255.0;
    resetTimingState();
    playerMv = MoveState{};
}

void Game::finishLoad() {
    quit = false;
    returnedToTitle = false;
    fade = 0.0;
    fadeOutFrames = fadeInFrames = 0;
    startFade(255.0, 30);
}

// Compares two command parameters of any Marshal value type (numbers, text,
// move routes, tones/colors, arrays, ...).
static bool sameCommandParam(const VPtr &a, const VPtr &b) {
    if (!a || !b) return a == b;
    if (a->type != b->type) return false;
    switch (a->type) {
    case Value::NIL: return true;
    case Value::BOOL: return a->b == b->b;
    case Value::INT: return a->i == b->i;
    case Value::FLOAT: return a->f == b->f;
    case Value::STR:
    case Value::SYM:
    case Value::CLASSREF: return a->s == b->s;
    case Value::USERDEF: return a->s == b->s && a->bytes == b->bytes;
    case Value::ARRAY: {
        if (a->items.size() != b->items.size()) return false;
        for (size_t i = 0; i < a->items.size(); ++i)
            if (!sameCommandParam(a->items[i], b->items[i])) return false;
        return true;
    }
    case Value::HASH: {
        if (a->pairs.size() != b->pairs.size()) return false;
        for (size_t i = 0; i < a->pairs.size(); ++i)
            if (!sameCommandParam(a->pairs[i].first, b->pairs[i].first) ||
                !sameCommandParam(a->pairs[i].second, b->pairs[i].second))
                return false;
        return true;
    }
    case Value::OBJECT:
    case Value::STRUCT: {
        if (a->ivars.size() != b->ivars.size()) return false;
        for (const auto &kv : a->ivars) {
            VPtr bv = ivGet(b, kv.first);
            if (!bv || !sameCommandParam(kv.second, bv)) return false;
        }
        return true;
    }
    default: return a->s == b->s && a->i == b->i && a->bytes == b->bytes;
    }
}

// Decodes a saved Ruby command list (RPG::EventCommand array) into the same
// shape as a decoded map page list.
static std::vector<rpg::EventCommand> decodeSavedCommands(const VPtr &listVal) {
    std::vector<rpg::EventCommand> out;
    if (!listVal || listVal->type != Value::ARRAY) return out;
    for (const VPtr &cmd : listVal->items) {
        rpg::EventCommand ec;
        if (cmd && cmd->type == Value::OBJECT) {
            ec.code = ivInt(cmd, "@code");
            ec.indent = ivInt(cmd, "@indent");
            if (VPtr par = ivGet(cmd, "@parameters"); par && par->type == Value::ARRAY)
                ec.parameters = par->items;
        } else {
            ec.code = -1;
        }
        out.push_back(std::move(ec));
    }
    return out;
}

static bool sameCommandList(const std::vector<rpg::EventCommand> &a,
                            const std::vector<rpg::EventCommand> &b, bool exact) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].code != b[i].code || a[i].indent != b[i].indent) return false;
        if (!exact) continue;
        if (a[i].parameters.size() != b[i].parameters.size()) return false;
        for (size_t k = 0; k < a[i].parameters.size(); ++k)
            if (!sameCommandParam(a[i].parameters[k], b[i].parameters[k])) return false;
    }
    return true;
}

// Scores how many saved RPG::EventPage fields a map page shares.
static int pageFieldScore(const rpg::EventPage &p, const VPtr &savedPage) {
    if (!savedPage || savedPage->type != Value::OBJECT) return 0;
    int score = 0;
    VPtr cond = ivGet(savedPage, "@condition");
    if (cond && cond->type == Value::OBJECT) {
        const rpg::PageCondition &c = p.condition;
        bool same = ivBool(cond, "@switch1_valid", false) == c.switch1Valid &&
                    ivBool(cond, "@switch2_valid", false) == c.switch2Valid &&
                    ivBool(cond, "@variable_valid", false) == c.variableValid &&
                    ivBool(cond, "@self_switch_valid", false) == c.selfSwitchValid;
        if (same && c.switch1Valid) same = ivInt(cond, "@switch1_id", -1) == c.switch1Id;
        if (same && c.switch2Valid) same = ivInt(cond, "@switch2_id", -1) == c.switch2Id;
        if (same && c.variableValid)
            same = ivInt(cond, "@variable_id", -1) == c.variableId &&
                   ivInt(cond, "@variable_value", 0) == c.variableValue;
        if (same && c.selfSwitchValid) {
            std::string ch = ivStr(cond, "@self_switch_ch");
            same = !ch.empty() && ch[0] == c.selfSwitchCh;
        }
        if (same) score += 8;
    }
    auto fieldInt = [&](const char *key, int value, int weight) {
        VPtr v = ivGet(savedPage, key);
        if (v && v->type == Value::INT && v->i == value) score += weight;
    };
    auto fieldBool = [&](const char *key, bool value, int weight) {
        VPtr v = ivGet(savedPage, key);
        if (v && v->type == Value::BOOL && v->b == value) score += weight;
    };
    fieldInt("@trigger", p.trigger, 4);
    fieldInt("@move_type", p.moveType, 3);
    fieldInt("@move_speed", p.moveSpeed, 2);
    fieldInt("@move_frequency", p.moveFrequency, 1);
    fieldInt("@priority_type", p.priorityType, 2);
    fieldBool("@through", p.through, 1);
    fieldBool("@direction_fix", p.directionFix, 1);
    fieldBool("@walk_anime", p.walkAnime, 1);
    fieldBool("@step_anime", p.stepAnime, 1);
    VPtr g = ivGet(savedPage, "@graphic");
    if (g && g->type == Value::OBJECT) {
        if (p.characterName == ivStr(g, "@character_name")) score += 2;
        if (p.characterIndex == ivInt(g, "@character_index", -1)) score += 1;
        if (p.tileId == ivInt(g, "@tile_id", -1)) score += 1;
        if (p.direction == ivInt(g, "@direction", -1)) score += 1;
        if (p.pattern == ivInt(g, "@pattern", -1)) score += 1;
    }
    return score;
}

// Finds the map page an original save's Game_Event @page came from. The saved
// page holds the same command list, so compare lists first and use the saved
// page fields to decide when several pages share a list.
static int matchSavedPage(const rpg::EventData &data, const VPtr &savedPage) {
    if (!savedPage || savedPage->type != Value::OBJECT) return -1;
    const std::vector<rpg::EventCommand> savedList = decodeSavedCommands(ivGet(savedPage, "@list"));
    if (savedList.empty()) return -1;
    int best = -1, bestScore = -1;
    for (int pass = 0; pass < 2 && best < 0; ++pass) {
        for (size_t pi = 0; pi < data.pages.size(); ++pi) {
            const rpg::EventPage &p = data.pages[pi];
            if (!sameCommandList(p.list, savedList, pass == 0)) continue;
            const int score = pageFieldScore(p, savedPage);
            if (score > bestScore) {
                bestScore = score;
                best = static_cast<int>(pi);
            }
        }
    }
    return best;
}

// A save's PNG sidecar is only a cache of the bitmap inside the .rvdata file.
// Reuse it while it shows exactly those pixels; rebuild it when it is missing,
// damaged or different (for example left by an older .csave in this slot).
// Rewriting it on every read made the save list stutter.
static bool ensureSaveThumbnail(const std::string &saveDir, const std::string &png,
                                const asset::Image &image) {
    std::vector<uint8_t> data;
    std::string error;
    asset::Image cached;
    if (asset::readFile(png, data, error) && asset::decodePng(data, cached, error) &&
        cached.width == image.width && cached.height == image.height &&
        cached.rgba == image.rgba)
        return true;
    std::error_code ec;
    std::filesystem::create_directories(saveDir, ec);
    return asset::writePng(png, image, error);
}

bool Game::loadRvdataSave(int slot, bool apply, SaveSlotInfo *info, std::string &error) {
    const std::string path = rvdataPath(slot);
    std::vector<VPtr> parts;
    try {
        parts = marshalLoadFileMany(path);
    } catch (const std::exception &e) {
        error = std::string("cannot read ") + path + ": " + e.what();
        return false;
    }
    if (parts.size() < 14) {
        error = "not a Changed save file: " + path;
        return false;
    }
    std::vector<std::pair<std::string, int>> chars;
    if (parts[0] && parts[0]->type == Value::ARRAY) {
        for (const VPtr &entry : parts[0]->items) {
            if (!entry || entry->type != Value::ARRAY || entry->items.size() < 2) continue;
            const VPtr &name = entry->items[0];
            const VPtr &index = entry->items[1];
            if (name && name->type == Value::STR)
                chars.emplace_back(name->s, index && index->type == Value::INT ? static_cast<int>(index->i) : 0);
        }
    }
    int savedFrameCount = parts[1] && parts[1]->type == Value::INT ? static_cast<int>(parts[1]->i) : 0;
    rpg::AudioRef bgm;
    if (parts[2]) {
        bgm.name = ivStr(parts[2], "@name");
        bgm.volume = ivInt(parts[2], "@volume", 100);
        bgm.pitch = ivInt(parts[2], "@pitch", 100);
    }
    rpg::AudioRef bgs;
    if (parts[3]) {
        bgs.name = ivStr(parts[3], "@name");
        bgs.volume = ivInt(parts[3], "@volume", 100);
        bgs.pitch = ivInt(parts[3], "@pitch", 100);
    }
    int savedVersion = parts[4] ? ivInt(parts[4], "@version_id", 0) : 0;
    int savedSaveCount = parts[4] ? ivInt(parts[4], "@save_count", 0) : 0;
    auto dataArray = [](const VPtr &v) -> VPtr {
        if (!v) return nullptr;
        if (v->type == Value::ARRAY) return v;
        if (v->type != Value::OBJECT) return nullptr;
        VPtr d = ivGet(v, "@data");
        return d && d->type == Value::ARRAY ? d : nullptr;
    };
    std::vector<bool> sw(switches.size(), false);
    if (VPtr data = dataArray(parts[6])) {
        for (size_t i = 1; i < data->items.size(); ++i) {
            const VPtr &v = data->items[i];
            if (!v || v->type != Value::BOOL || !v->b) continue;
            if (i >= sw.size()) sw.resize(i + 1, false);
            sw[i] = true;
        }
    }
    std::vector<long long> vars(variables.size(), 0);
    if (VPtr data = dataArray(parts[7])) {
        for (size_t i = 1; i < data->items.size(); ++i) {
            const VPtr &v = data->items[i];
            long long value = 0;
            if (v && v->type == Value::INT) value = v->i;
            else if (v && v->type == Value::FLOAT) value = static_cast<long long>(v->f);
            if (i >= vars.size()) vars.resize(i + 1, 0);
            vars[i] = value;
        }
    }
    std::map<std::string, bool> selfs;
    if (parts[8] && parts[8]->type == Value::OBJECT) {
        if (VPtr data = ivGet(parts[8], "@data"); data && data->type == Value::HASH) {
            for (const auto &kv : data->pairs) {
                const VPtr &key = kv.first;
                const VPtr &val = kv.second;
                if (!key || key->type != Value::ARRAY || key->items.size() < 3) continue;
                if (!val || val->type != Value::BOOL || !val->b) continue;
                int map = key->items[0] && key->items[0]->type == Value::INT ? static_cast<int>(key->items[0]->i) : 0;
                int event = key->items[1] && key->items[1]->type == Value::INT ? static_cast<int>(key->items[1]->i) : 0;
                std::string ch = key->items[2] && key->items[2]->type == Value::STR ? key->items[2]->s : "A";
                selfs[selfKeyOn(map, event, ch.empty() ? 'A' : ch[0])] = true;
            }
        }
    }
    struct SavedActor {
        std::string name, sheet, face;
        int index = 0, faceIndex = 0;
    };
    std::map<int, SavedActor> savedActors;
    if (parts[9] && parts[9]->type == Value::OBJECT) {
        if (VPtr data = ivGet(parts[9], "@data"); data && data->type == Value::ARRAY) {
            for (size_t i = 1; i < data->items.size(); ++i) {
                const VPtr &v = data->items[i];
                if (!v || v->type != Value::OBJECT) continue;
                int id = ivInt(v, "@actor_id", static_cast<int>(i));
                SavedActor a;
                a.name = ivStr(v, "@name");
                a.sheet = ivStr(v, "@character_name");
                a.index = ivInt(v, "@character_index", 0);
                a.face = ivStr(v, "@face_name");
                a.faceIndex = ivInt(v, "@face_index", 0);
                savedActors[id] = a;
            }
        }
    }
    int savedMapId = db.system.startMapId;
    int savedDisplayX = -1, savedDisplayY = -1;
    int savedParallaxX = 0, savedParallaxY = 0;
    int savedWeatherType = 0, savedWeatherTypeTarget = 0, savedWeatherDuration = 0;
    double savedWeatherMax = 0.0, savedWeatherMaxTarget = 0.0;
    if (parts[12] && parts[12]->type == Value::OBJECT) {
        savedMapId = ivInt(parts[12], "@map_id", savedMapId);
        savedDisplayX = ivInt(parts[12], "@display_x", -1);
        savedDisplayY = ivInt(parts[12], "@display_y", -1);
        savedParallaxX = ivInt(parts[12], "@parallax_x", 0);
        savedParallaxY = ivInt(parts[12], "@parallax_y", 0);
        VPtr screen = ivGet(parts[12], "@screen");
        if (screen && screen->type == Value::OBJECT) {
            savedWeatherType = ivInt(screen, "@weather_type", 0);
            savedWeatherTypeTarget = ivInt(screen, "@weather_type_target", 0);
            savedWeatherDuration = ivInt(screen, "@weather_duration", 0);
            savedWeatherMax = ivFloat(screen, "@weather_max", 0.0);
            savedWeatherMaxTarget = ivFloat(screen, "@weather_max_target", 0.0);
        }
    }
    struct SavedEventState {
        int x = 0, y = 0, dir = 2, realX = 0, realY = 0, pattern = 1, originalPattern = 1;
        double animeCount = 0.0;
        int stopCount = 0, waitCount = 0, jumpCount = 0, jumpPeak = 0, moveSpeed = 4;
        int moveFrequency = 6, moveType = 0, opacity = 255, blendType = 0;
        bool moveFailed = false, walkAnime = true, stepAnime = false, directionFix = false;
        bool transparent = false;
        int tileId = 0, priorityType = 1, trigger = 0, through = 0, erased = 0, locked = 0;
        std::string graphicName;
        int graphicIndex = 0;
        int pageIndex = -1;
        int originalDir = 2;
    };
    std::map<int, SavedEventState> savedEvents;
    if (parts[12] && parts[12]->type == Value::OBJECT) {
        VPtr evs = ivGet(parts[12], "@events");
        if (evs && evs->type == Value::HASH) {
            for (const auto &kv : evs->pairs) {
                if (!kv.first || kv.first->type != Value::INT) continue;
                if (!kv.second || kv.second->type != Value::OBJECT) continue;
                const VPtr &v = kv.second;
                SavedEventState es;
                es.x = ivInt(v, "@x", 0);
                es.y = ivInt(v, "@y", 0);
                es.dir = ivInt(v, "@direction", 2);
                es.realX = ivInt(v, "@real_x", es.x * 256);
                es.realY = ivInt(v, "@real_y", es.y * 256);
                es.pattern = ivInt(v, "@pattern", 1);
                es.originalPattern = ivInt(v, "@original_pattern", 1);
                es.animeCount = ivFloat(v, "@anime_count", 0.0);
                es.stopCount = ivInt(v, "@stop_count", 0);
                es.waitCount = ivInt(v, "@wait_count", 0);
                es.jumpCount = ivInt(v, "@jump_count", 0);
                es.jumpPeak = ivInt(v, "@jump_peak", 0);
                es.moveFailed = ivBool(v, "@move_failed", false);
                es.moveSpeed = ivInt(v, "@move_speed", 4);
                es.moveFrequency = ivInt(v, "@move_frequency", 6);
                es.moveType = ivInt(v, "@move_type", 0);
                es.walkAnime = ivBool(v, "@walk_anime", true);
                es.stepAnime = ivBool(v, "@step_anime", false);
                es.directionFix = ivBool(v, "@direction_fix", false);
                es.transparent = ivBool(v, "@transparent", false);
                es.opacity = ivInt(v, "@opacity", 255);
                es.blendType = ivInt(v, "@blend_type", 0);
                es.tileId = ivInt(v, "@tile_id", 0);
                es.priorityType = ivInt(v, "@priority_type", 1);
                es.trigger = ivInt(v, "@trigger", 0);
                es.through = ivBool(v, "@through", false) ? 1 : 0;
                es.erased = ivBool(v, "@erased", false) ? 1 : 0;
                es.locked = ivBool(v, "@locked", false) ? 1 : 0;
                es.originalDir = ivInt(v, "@original_direction", es.dir);
                es.graphicName = ivStr(v, "@character_name");
                es.graphicIndex = ivInt(v, "@character_index", 0);
                if (apply) {
                    if (const rpg::MapData *sm = db.map(savedMapId)) {
                        auto eit = sm->events.find(static_cast<int>(kv.first->i));
                        if (eit != sm->events.end())
                            es.pageIndex = matchSavedPage(eit->second, ivGet(v, "@page"));
                    }
                }
                savedEvents[static_cast<int>(kv.first->i)] = es;
            }
        }
    }
    std::vector<int> memberIds;
    int savedGold = 0, savedSteps = 0;
    if (parts[10] && parts[10]->type == Value::OBJECT) {
        memberIds = ivIntArr(parts[10], "@actors");
        savedGold = ivInt(parts[10], "@gold", 0);
        savedSteps = ivInt(parts[10], "@steps", 0);
    }
    int savedX = 0, savedY = 0, savedDir = 2, savedCharIndex = 0;
    bool savedThrough = false;
    std::string savedCharName;
    MoveState savedMv;
    if (parts[13] && parts[13]->type == Value::OBJECT) {
        const VPtr &p = parts[13];
        savedX = ivInt(p, "@x", 0);
        savedY = ivInt(p, "@y", 0);
        savedDir = ivInt(p, "@direction", 2);
        savedCharName = ivStr(p, "@character_name");
        savedCharIndex = ivInt(p, "@character_index", 0);
        savedThrough = ivBool(p, "@through", false);
        savedMv.realX = ivInt(p, "@real_x", savedX * 256);
        savedMv.realY = ivInt(p, "@real_y", savedY * 256);
        savedMv.pattern = ivInt(p, "@pattern", 1);
        savedMv.originalPattern = ivInt(p, "@original_pattern", 1);
        savedMv.animeCount = ivFloat(p, "@anime_count", 0.0);
        savedMv.stopCount = ivInt(p, "@stop_count", 0);
        savedMv.waitCount = ivInt(p, "@wait_count", 0);
        savedMv.jumpCount = ivInt(p, "@jump_count", 0);
        savedMv.jumpPeak = ivInt(p, "@jump_peak", 0);
        savedMv.moveFailed = ivBool(p, "@move_failed", false);
        savedMv.moveSpeed = ivInt(p, "@move_speed", 4);
        savedMv.moveFrequency = ivInt(p, "@move_frequency", 6);
        savedMv.moveType = ivInt(p, "@move_type", 0);
        savedMv.walkAnime = ivBool(p, "@walk_anime", true);
        savedMv.stepAnime = ivBool(p, "@step_anime", false);
        savedMv.directionFix = ivBool(p, "@direction_fix", false);
        savedMv.transparent = ivBool(p, "@transparent", false);
        savedMv.opacity = ivInt(p, "@opacity", 255);
        savedMv.blendType = ivInt(p, "@blend_type", 0);
    }
    if (info) {
        info->slot = slot;
        info->exists = true;
        info->playtimeSec = savedFrameCount / 60;
        info->gold = savedGold;
        info->partyChars = chars;
        auto mi = db.mapInfos.find(savedMapId);
        if (mi != db.mapInfos.end()) info->mapName = mi->second.name;
        std::string png = screenshotPath(slot);
        if (parts.size() > 14 && parts[14] && parts[14]->type == Value::USERDEF &&
            parts[14]->s == "Bitmap" && parts[14]->bytes.size() > 8) {
            const std::vector<uint8_t> &b = parts[14]->bytes;
            uint32_t w = uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) |
                         (uint32_t(b[3]) << 24);
            uint32_t h = uint32_t(b[4]) | (uint32_t(b[5]) << 8) | (uint32_t(b[6]) << 16) |
                         (uint32_t(b[7]) << 24);
            if (w > 0 && h > 0 && w <= 4096 && h <= 4096) {
                try {
                    std::string raw = rgss::zlibInflate(b.data() + 8, b.size() - 8);
                    if (raw.size() >= static_cast<size_t>(w) * h * 4) {
                        asset::Image img;
                        img.width = static_cast<int>(w);
                        img.height = static_cast<int>(h);
                        img.rgba.resize(static_cast<size_t>(w) * h * 4);
                        // RGSS Bitmap memory is stored bottom-up (the same
                        // order the game's Bitmap#_dump copies it), and the
                        // bytes are BGRA. Flip the rows and swap red/blue so
                        // the save image is upright.
                        const unsigned char *rawBytes = reinterpret_cast<const unsigned char *>(raw.data());
                        for (uint32_t y = 0; y < h; ++y) {
                            for (uint32_t x = 0; x < w; ++x) {
                                const unsigned char *s = rawBytes + (static_cast<size_t>(y) * w + x) * 4;
                                unsigned char *d =
                                    &img.rgba[(static_cast<size_t>(h - 1 - y) * w + x) * 4];
                                d[0] = s[2];
                                d[1] = s[1];
                                d[2] = s[0];
                                d[3] = 255;
                            }
                        }
                        if (ensureSaveThumbnail(saveDir, png, img)) info->screenshot = png;
                    }
                } catch (const std::exception &) {
                }
            }
        }
    }
    if (!apply) return true;

    switches = std::move(sw);
    variables = std::move(vars);
    selfSwitches = std::move(selfs);
    db.actors = defaultActors;
    for (const auto &kv : savedActors) {
        if (kv.first <= 0 || kv.first >= static_cast<int>(db.actors.size())) continue;
        rpg::Actor &a = db.actors[kv.first];
        a.name = kv.second.name;
        a.characterName = kv.second.sheet;
        a.characterIndex = kv.second.index;
        a.faceName = kv.second.face;
        a.faceIndex = kv.second.faceIndex;
    }
    if (db.actors.size() > 1) db.actors[1].name = playerName.empty() ? "Colin" : playerName;
    party = memberIds.empty() ? db.system.partyMembers : memberIds;
    gold = savedGold;
    steps = savedSteps;
    frameCount = savedFrameCount;
    saveCount = savedSaveCount;
    resetTransientState();
    setupMap(savedMapId);
    placePlayer(savedX, savedY, savedDir, false);
    weatherType = savedWeatherType;
    weatherTypeTarget = savedWeatherTypeTarget;
    weatherDuration = savedWeatherDuration;
    weatherMax = savedWeatherMax;
    weatherMaxTarget = savedWeatherMaxTarget;
    weatherPower = weatherType == 0 ? 0 : std::max(0, static_cast<int>(std::lround(weatherMax / 4.0)) - 1);
    // The original load_game keeps the saved map state only when the save
    // version matches the current data version. Otherwise it calls
    // $game_map.setup and $game_player.center, which resets the camera.
    bool versionMatches = savedVersion == db.system.versionId;
    if (versionMatches && savedDisplayX >= 0 && savedDisplayY >= 0) {
        int maxX = map ? std::max(0, (map->width - 17) * 256) : 0;
        int maxY = map ? std::max(0, (map->height - 13) * 256) : 0;
        displayX = std::max(0, std::min(savedDisplayX, maxX));
        displayY = std::max(0, std::min(savedDisplayY, maxY));
        parallaxX = savedParallaxX;
        parallaxY = savedParallaxY;
    }
    playerMv = savedMv;
    playerMv.hasGraphic = true;
    playerMv.graphicName = savedCharName;
    playerMv.graphicIndex = savedCharIndex;
    playerThrough = savedThrough;
    if (versionMatches) {
        for (RuntimeEvent &ev : events) {
            if (!ev.data) continue;
            auto it = savedEvents.find(ev.data->id);
            if (it == savedEvents.end()) continue;
            const SavedEventState &es = it->second;
            ev.x = es.x; ev.y = es.y; ev.dir = es.dir; ev.originalDir = es.originalDir;
            ev.mv.realX = es.realX; ev.mv.realY = es.realY;
            ev.mv.pattern = es.pattern; ev.mv.originalPattern = es.originalPattern;
            ev.mv.animeCount = es.animeCount; ev.mv.stopCount = es.stopCount;
            ev.mv.waitCount = es.waitCount; ev.mv.jumpCount = es.jumpCount;
            ev.mv.jumpPeak = es.jumpPeak; ev.mv.moveFailed = es.moveFailed;
            ev.mv.moveSpeed = es.moveSpeed; ev.mv.moveFrequency = es.moveFrequency;
            ev.mv.moveType = es.moveType; ev.mv.walkAnime = es.walkAnime;
            ev.mv.stepAnime = es.stepAnime; ev.mv.directionFix = es.directionFix;
            ev.mv.transparent = es.transparent; ev.mv.opacity = es.opacity;
            ev.mv.blendType = es.blendType;
            if (!es.graphicName.empty()) {
                ev.mv.hasGraphic = true;
                ev.mv.graphicName = es.graphicName;
                ev.mv.graphicIndex = es.graphicIndex;
            }
            ev.erased = es.erased != 0; ev.through = es.through != 0;
            ev.tileId = es.tileId; ev.priorityType = es.priorityType;
            ev.trigger = es.trigger; ev.locked = es.locked != 0;
            if (es.pageIndex >= 0 && es.pageIndex < static_cast<int>(ev.data->pages.size())) {
                ev.pageIndex = es.pageIndex;
                ev.page = &ev.data->pages[es.pageIndex];
            }
        }
        // The original keeps the saved need_refresh flag and refreshes event
        // pages on the first map update, unless Timing's common-event top-up
        // finds an old save and calls refresh during load.
        needRefresh = ivBool(parts[12], "@need_refresh", false);
        VPtr commonEvents = ivGet(parts[12], "@common_events");
        int savedCommonCount = commonEvents && commonEvents->type == Value::HASH
                                   ? static_cast<int>(commonEvents->pairs.size())
                                   : 0;
        int needCommonCount = db.commonEvents.empty()
                                  ? 0
                                  : static_cast<int>(db.commonEvents.size()) - 1;
        if (savedCommonCount < needCommonCount) {
            needRefresh = false;
            refreshEvents();
        }
    }
    rebuildEventIndex();
    // Original saves keep the running map interpreter in $game_map. An older
    // save version runs $game_map.setup, which replaces the events and camera
    // but does not touch @interpreter, so restore the saved interpreter in
    // both cases and use its exact saved command list.
    if (parts[12] && parts[12]->type == Value::OBJECT) {
        VPtr interp = ivGet(parts[12], "@interpreter");
        if (interp && interp->type == Value::OBJECT) {
            VPtr rawList = ivGet(interp, "@list");
            bool listPresent = rawList && rawList->type == Value::ARRAY;
            std::vector<rpg::EventCommand> savedList =
                listPresent ? decodeSavedCommands(rawList) : std::vector<rpg::EventCommand>{};
            int savedIndex = ivInt(interp, "@index", 0);
            mapInterp.clear();
            mapInterp.g = this;
            mapInterp.list = std::move(savedList);
            mapInterp.eventId = ivInt(interp, "@event_id", 0);
            mapInterp.mapId = ivInt(interp, "@map_id", savedMapId);
            mapInterp.originalEventId = ivInt(interp, "@original_event_id", mapInterp.eventId);
            mapInterp.originalMapId = mapInterp.mapId;
            mapInterp.index = static_cast<size_t>(std::max(0, savedIndex));
            mapInterp.depth = ivInt(interp, "@depth", 0);
            mapInterp.waitCount = std::max(0, ivInt(interp, "@wait_count", 0));
            mapInterp.messageWaiting = ivBool(interp, "@message_waiting", false);
            mapInterp.cantSpeedUp = ivInt(interp, "@cantSpeedUp", 0) != 0;
            mapInterp.cantSpeedDown = ivInt(interp, "@cantSpeedDown", 0) != 0;
            if (VPtr br = ivGet(interp, "@branch"); br && br->type == Value::HASH) {
                for (const auto &kv : br->pairs) {
                    if (!kv.first || kv.first->type != Value::INT || !kv.second) continue;
                    int bv = 0;
                    if (kv.second->type == Value::INT) bv = static_cast<int>(kv.second->i);
                    else if (kv.second->type == Value::BOOL) bv = kv.second->b ? 1 : 0;
                    else continue;
                    mapInterp.branch[static_cast<int>(kv.first->i)] = bv;
                }
            }
            mapInterp.running = listPresent;
            // This list comes from one of the event's pages; find that page so
            // a later .csave keeps the right one.
            if (mapInterp.originalEventId > 0) {
                if (const rpg::MapData *m = db.map(mapInterp.originalMapId)) {
                    auto eit = m->events.find(mapInterp.originalEventId);
                    if (eit != m->events.end()) {
                        auto sit = savedEvents.find(mapInterp.originalEventId);
                        const int pageHint = sit != savedEvents.end() ? sit->second.pageIndex : -1;
                        int bestPage = -1, bestScore = -1;
                        for (size_t pi = 0; pi < eit->second.pages.size(); ++pi) {
                            const rpg::EventPage &p = eit->second.pages[pi];
                            bool exact = sameCommandList(p.list, mapInterp.list, true);
                            if (!exact && !sameCommandList(p.list, mapInterp.list, false)) continue;
                            int score = exact ? 2 : 0;
                            if (p.trigger != 4) score += 1;
                            if (static_cast<int>(pi) == pageHint) score += 8;
                            if (sit != savedEvents.end() && sit->second.trigger == p.trigger) score += 2;
                            if (score > bestScore) {
                                bestScore = score;
                                bestPage = static_cast<int>(pi);
                            }
                        }
                        if (bestPage >= 0) mapInterp.pageIndex = bestPage;
                    }
                }
            }
            db.releaseMapsExcept(savedMapId);
        }
    }
    // RPG::BGM#play / RPG::BGS#play with an empty name resets RPG::*::last to
    // the default track (volume 100, pitch 100), which is what the snapshot
    // reads after load.
    if (bgm.name.empty()) {
        bgm.volume = 100;
        bgm.pitch = 100;
    }
    if (bgs.name.empty()) {
        bgs.volume = 100;
        bgs.pitch = 100;
    }
    applyMapAudio(bgm, bgs);
    resetWeatherSprites();
    updateWeatherSprites();
    finishLoad();
    return true;
}

// Text lines on the page that starts at `page`: four fit in the message
// window; a page past the last line has none (the number-input page).
static int messageLinesOnPage(int lineCount, int page) {
    if (page < 0 || page >= lineCount) return 0;
    return std::min(4, lineCount - page);
}

bool Game::showMessage(const std::vector<std::string> &lines, const std::string &face,
                       int faceIndex, int background, int position) {
    if (!interactive) return false;
    messageBox = MessageState{};
    // Window_Message: 544 px window with 16 px padding; a face uses 96 px plus
    // 16 px gap, so the text area is 512 px or 400 px wide.
    const int wrapWidth = face.empty() ? kMessageTextWidth : kMessageFaceTextWidth;
    // A loaded translation turns on the wrapped dialogue layout for the whole
    // message: every line wraps to the window, including lines without a row
    // in the translation file. Without a translation the original one-row
    // layout and centring stay unchanged.
    const bool wrappedLayout = translation.active();
    for (const std::string &l : lines) {
        std::string translated = localizeText(l);
        std::string text = formatText(translated);
        traceText(text);
        if (!wrappedLayout) {
            size_t spaces = text.find_first_not_of(' ');
            if (spaces == std::string::npos) spaces = text.size();
            if (spaces >= 2) {
                messageBox.lines.push_back(text.substr(spaces));
                messageBox.centerLine.push_back(1);
            } else {
                messageBox.lines.push_back(text);
                messageBox.centerLine.push_back(0);
            }
            continue;
        }
        bool centerFromSource = false;
        {
            std::string original = formatText(l);
            size_t spaces = original.find_first_not_of(' ');
            if (spaces == std::string::npos) spaces = original.size();
            centerFromSource = spaces >= 2;
        }
        for (const MessageLine &line :
             wrapMessageText(text, centerFromSource, wrapWidth, measureText)) {
            messageBox.lines.push_back(line.text);
            messageBox.centerLine.push_back(line.centered ? 1 : 0);
        }
    }
    messageBox.faceName = face;
    messageBox.faceIndex = faceIndex;
    messageBox.background = std::max(0, std::min(background, 2));
    messageBox.position = std::max(0, std::min(position, 2));
    messageBox.active = true;
    int count = messageLinesOnPage(static_cast<int>(messageBox.lines.size()), 0);
    for (int i = 0; i < count; ++i) messageBox.pageChars += utf8Count(messageBox.lines[i]);
    messageBox.done = messageBox.pageChars == 0;
    return true;
}

void Game::updateMessage() {
    if (!messageBox.active) return;
    if (skipActive()) {
        // Holding Ctrl: show the page at once, then advance it quickly.
        messageBox.charsShown = messageBox.pageChars;
        messageBox.done = true;
    }
    if (!messageBox.done) {
        messageBox.charsShown = std::min(messageBox.pageChars, messageBox.charsShown + 2);
        if (messageBox.charsShown >= messageBox.pageChars) messageBox.done = true;
        else return;
    }
    // A Show Text followed by Input Number opens the number window after its
    // last page, on the row below the last text line. A long translation can
    // add pages, so show them first; when the last page is full, the number
    // window gets its own page after it.
    if (messageBox.numberPending) {
        const int total = static_cast<int>(messageBox.lines.size());
        const int onPage = messageLinesOnPage(total, messageBox.page);
        if (messageBox.page >= total || (messageBox.page + 4 >= total && onPage < 4)) {
            messageBox.numberPending = false;
            startNumberInput(messageBox.numberVarId, messageBox.numberDigits);
            return;
        }
    }
    if (numberInput.active) return;   // wait for the player to confirm the number
    ++messageBox.pauseFrames;
    // Window_Message#input_pause also fires while Ctrl is held. A short
    // delay mirrors the original wait between pages.
    if (skipActive() && messageBox.pauseFrames >= 3) acceptMessage();
}

void Game::acceptMessage() {
    if (!messageBox.active) return;
    if (numberInput.active) return;
    if (!messageBox.done) {
        messageBox.charsShown = messageBox.pageChars;
        messageBox.done = true;
        return;
    }
    // On the last page of a Show Text + Input Number message the text box
    // stays open for the number window. A full last page has no free row
    // below the text, so the message moves to an empty page that holds just
    // the number row.
    if (messageBox.numberPending) {
        const int total = static_cast<int>(messageBox.lines.size());
        const int onPage = messageLinesOnPage(total, messageBox.page);
        if (messageBox.page >= total) return;   // the number page is next
        if (messageBox.page + 4 >= total) {
            if (onPage < 4) return;             // the number row fits below the text
            messageBox.page = total;
            messageBox.charsShown = 0;
            messageBox.pageChars = 0;
            messageBox.pauseFrames = 0;
            messageBox.done = true;
            return;
        }
    }
    int next = messageBox.page + 4;
    if (next < static_cast<int>(messageBox.lines.size())) {
        messageBox.page = next;
        messageBox.charsShown = 0;
        messageBox.pageChars = 0;
        messageBox.pauseFrames = 0;
        int count = messageLinesOnPage(static_cast<int>(messageBox.lines.size()), next);
        for (int i = 0; i < count; ++i) messageBox.pageChars += utf8Count(messageBox.lines[next + i]);
        messageBox.done = messageBox.pageChars == 0;
    } else {
        messageBox.active = false;
    }
}

void Game::startNumberInput(int variableId, int digits) {
    digits = std::max(1, std::min(digits, 6));
    int limit = 1;
    for (int i = 0; i < digits; ++i) limit *= 10;
    long long cur = 0;
    if (variableId >= 0 && variableId < static_cast<int>(variables.size()))
        cur = variables[variableId];
    numberInput = NumberInputState{};
    numberInput.active = true;
    numberInput.variableId = variableId;
    numberInput.digits = digits;
    numberInput.number = static_cast<int>(std::max<long long>(0, std::min<long long>(cur, limit - 1)));
}

void Game::showNumberInput(int variableId, int digits) {
    // Game_Message#clear resets the window to background 0 and position 2;
    // the empty message window then holds just the number row.
    messageBox = MessageState{};
    messageBox.background = 0;
    messageBox.position = 2;
    messageBox.active = true;
    messageBox.done = true;
    startNumberInput(variableId, digits);
}

void Game::numberInputDigit(int delta) {
    if (!numberInput.active || numberInput.digits <= 0) return;
    int place = 1;
    for (int i = numberInput.digits - 1 - numberInput.index; i > 0; --i) place *= 10;
    int digit = (numberInput.number / place) % 10;
    int next = (digit + delta + 10) % 10;
    numberInput.number += (next - digit) * place;
}

void Game::numberInputCursor(int delta) {
    if (!numberInput.active || numberInput.digits <= 0) return;
    int n = numberInput.digits;
    numberInput.index = (numberInput.index + delta + n) % n;
}

void Game::acceptNumberInput() {
    if (!numberInput.active) return;
    int id = numberInput.variableId;
    traceChoice({}, numberInput.number);
    if (id >= 0 && id < static_cast<int>(variables.size())) variables[id] = numberInput.number;
    numberInput.active = false;
    messageBox.active = false;
    needRefresh = true;
}

void Game::moveChoice(int delta) {
    if (!choiceBox.active || choiceBox.options.empty()) return;
    int n = static_cast<int>(choiceBox.options.size());
    choiceBox.cursor = (choiceBox.cursor + delta + n) % n;
}

void Game::acceptChoice() {
    if (!choiceBox.active) return;
    choiceBox.result = choiceBox.cursor;
}

void Game::cancelChoice() {
    if (!choiceBox.active) return;
    // Window_Message#input_choice ignores Cancel when cancel_type is 0.
    if (choiceBox.cancelType <= 0) return;
    choiceBox.result = choiceBox.cancelType - 1;
}

bool Game::choose(const std::vector<std::string> &options, int &answer, int cancelType) {
    if (!interactive) {
        choice(options, answer, cancelType);
        return true;
    }
    std::vector<std::string> localized;
    localized.reserve(options.size());
    for (const std::string &o : options) localized.push_back(localizeText(o));
    if (!choiceBox.active) {
        choiceBox = ChoiceState{};
        choiceBox.active = true;
        for (const std::string &o : localized) choiceBox.options.push_back(formatText(o));
        choiceBox.cursor = 0;
        choiceBox.result = -1;
        choiceBox.cancelType = cancelType;
        if (options.empty()) {
            // Number input has no list to pick from: use the default.
            answer = defaultChoice;
            choiceBox.active = false;
            traceChoice(localized, answer);
            return true;
        }
    }
    if (choiceBox.result < 0) return false;
    // A normal answer is the cursor (0..n-1). Cancel already turned into
    // cancelType - 1 when it was pressed, which can be 4 for When Cancel.
    answer = std::max(0, choiceBox.result);
    traceChoice(localized, answer);
    choiceBox = ChoiceState{};
    return true;
}

std::string Game::iniPath() const {
    std::filesystem::path dir(dataDir);
    std::string name = dir.filename().string();
    for (char &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (name == "data" && dir.has_parent_path()) dir = dir.parent_path();
    return (dir / "Game.ini").string();
}

static bool iniReadValue(const std::string &path, const std::string &section,
                         const std::string &key, std::string &value) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string line, current;
    bool first = true;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (first && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
            line.erase(0, 3);
        first = false;
        std::string t = trimText(line);
        if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
            current = trimText(t.substr(1, t.size() - 2));
            continue;
        }
        if (current != section || t.empty() || t[0] == ';' || t[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        if (trimText(line.substr(0, eq)) == key) {
            value = trimText(line.substr(eq + 1));
            return true;
        }
    }
    return false;
}

std::string Game::iniGet(const std::string &section, const std::string &key) const {
    std::string value;
    if (!iniStorePath.empty() && iniReadValue(iniStorePath, section, key, value)) return value;
    if (iniReadValue(iniPath(), section, key, value)) return value;
    return "";
}

void Game::iniSet(const std::string &section, const std::string &key, const std::string &value) {
    // Writes go to the Whiteout-owned override file, never to the game copy's
    // Game.ini.
    std::string path = iniStorePath;
    if (path.empty()) {
        path = saveDir.empty() ? std::string("game_settings.ini")
                               : (std::filesystem::path(saveDir) / "game_settings.ini").string();
    }
    {
        std::error_code ec;
        std::filesystem::path parent = std::filesystem::path(path).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    }
    std::vector<std::string> lines;
    {
        std::ifstream in(path, std::ios::binary);
        std::string line;
        bool first = true;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (first && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
                line.erase(0, 3);
            first = false;
            lines.push_back(line);
        }
    }
    int sectionAt = -1, nextSection = static_cast<int>(lines.size()), keyAt = -1;
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        std::string t = trimText(lines[i]);
        if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
            if (sectionAt >= 0) { nextSection = i; break; }
            if (trimText(t.substr(1, t.size() - 2)) == section) sectionAt = i;
        } else if (sectionAt >= 0 && i > sectionAt) {
            size_t eq = lines[i].find('=');
            if (eq != std::string::npos && trimText(lines[i].substr(0, eq)) == key) { keyAt = i; break; }
        }
    }
    std::string entry = key + "=" + value;
    if (keyAt >= 0) {
        lines[keyAt] = entry;
    } else if (sectionAt >= 0) {
        lines.insert(lines.begin() + nextSection, entry);
    } else {
        if (!lines.empty() && !lines.back().empty()) lines.push_back("");
        lines.push_back("[" + section + "]");
        lines.push_back(entry);
    }
    std::string data;
    for (const std::string &l : lines) data += l + "\n";
    std::string error;
    platform::writeFileAtomic(path, data, error);
}

bool Game::loadTranslation() {
    translation = TranslationTable{};
    language.clear();
    translationError.clear();
    if (!useTranslations) return true;
    std::string value = iniGet("Whiteout", "Language");
    if (value.empty()) value = iniGet("Game", "Language");
    if (translationDisabled(value)) return true;
    language = trimText(value);
    std::string settingsDir;
    if (!iniStorePath.empty()) settingsDir = std::filesystem::path(iniStorePath).parent_path().string();
    std::string path = findTranslationFile(language, dataDir, settingsDir);
    if (path.empty()) {
        translation.language = language;
        translationError = "language \"" + language + "\": translation file not found";
        return false;
    }
    if (!loadTranslationFile(path, language, translation, translationError)) {
        translation = TranslationTable{};
        translation.language = language;
        return false;
    }
    return true;
}

std::string Game::translationStatus() const {
    if (!translationError.empty()) return translationError;
    if (translation.path.empty()) return "off";
    return language + " (" + std::to_string(translation.strings) + " strings) from " +
           translation.path;
}

void Game::script(const std::string &code, Interpreter *interp) {
    std::string trimmed = code;
    while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == ' ')) trimmed.pop_back();
    std::string line = "[script] " + trimmed;
    // Parallel events repeat their script calls every frame; log changes only.
    // The script still runs every time: assignments and load_game must not be
    // skipped just because the same line ran on the previous frame.
    bool report = transcript.empty() || transcript.back() != line;
    if (report) {
        transcript.push_back(line);
        traceScript(trimmed);
    }
    // The game's custom scripts use a small set of calls. Run the ones that
    // change state instead of only logging them.
    std::istringstream scriptLines(trimmed);
    std::string row;
    while (std::getline(scriptLines, row)) {
        row = trimText(row);
        if (row.empty()) continue;
        auto callArgs = [&](const std::string &prefix, std::vector<std::string> &args) -> bool {
            if (row.compare(0, prefix.size(), prefix) != 0) return false;
            size_t open = row.find('(', prefix.size());
            size_t close = row.rfind(')');
            if (open == std::string::npos || close == std::string::npos || close < open) return false;
            args = parseCallArgs(row.substr(open + 1, close - open - 1));
            return true;
        };
        std::vector<std::string> args;
        if (callArgs("IniUtil.read", args) && args.size() >= 2) {
            std::string value = iniGet(args[0], args[1]);
            if (args.size() >= 3) {
                int vid = std::atoi(args[2].c_str());
                if (vid >= 0 && vid < static_cast<int>(variables.size()))
                    variables[vid] = std::atoll(value.c_str());
            }
        } else if (callArgs("IniUtil.write", args) && args.size() >= 3) {
            iniSet(args[0], args[1], args[2]);
        } else if (row.compare(0, 11, "$isSpeeded ") == 0) {
            size_t eq = row.find('=');
            if (eq != std::string::npos) isSpeeded = std::atoi(trimText(row.substr(eq + 1)).c_str()) != 0;
        } else if (row.compare(0, 12, "$isAllRight ") == 0) {
            size_t eq = row.find('=');
            if (eq != std::string::npos) isAllRight = std::atoi(trimText(row.substr(eq + 1)).c_str());
        } else if (row.rfind("$noTitleEasterEgg", 0) == 0) {
            size_t eq = row.find('=');
            if (eq != std::string::npos)
                noTitleEasterEgg = std::atoi(trimText(row.substr(eq + 1)).c_str()) != 0;
        } else if (row.rfind("@cantSpeedUp", 0) == 0) {
            // Timing patch v8.2: the speed arrow's own event keeps its waits
            // at normal speed while the rest of the map is skipped.
            size_t eq = row.find('=');
            if (eq != std::string::npos && interp)
                interp->cantSpeedUp = std::atoi(trimText(row.substr(eq + 1)).c_str()) != 0;
        } else if (row.rfind("@cantSpeedDown", 0) == 0) {
            // Timing: keep the map interpreter on the normal path while slow
            // motion would otherwise skip its ticks.
            size_t eq = row.find('=');
            if (eq != std::string::npos && interp)
                interp->cantSpeedDown = std::atoi(trimText(row.substr(eq + 1)).c_str()) != 0;
        } else if (row.rfind("load_game(", 0) == 0) {
            // Game_Interpreter#load_game with Timing's latest_file_index
            // helper (CE17 auto-load). The client performs the actual load
            // after this frame, like the original scene change.
            size_t close = row.rfind(')');
            if (close != std::string::npos && close > 10) {
                std::string arg = trimText(row.substr(10, close - 10));
                if (arg == "latest_file_index") {
                    pendingLoadSlot = countSaves() == 0 ? -1 : latestSaveSlot(false);
                } else {
                    char *endp = nullptr;
                    long value = std::strtol(arg.c_str(), &endp, 10);
                    if (endp != arg.c_str()) pendingLoadSlot = value < 0 ? -1 : static_cast<int>(value);
                }
            }
        } else if (row.find("set_achievement") != std::string::npos) {
            // SteamUserStatsLite.instance.set_achievement '1/0' (CE1..CE7).
            // Keep the unlocked IDs in a local list so the special edition's
            // achievements work without Steam.
            size_t pos = row.find("set_achievement") + std::strlen("set_achievement");
            size_t q1 = row.find_first_of("'\"", pos);
            if (q1 != std::string::npos) {
                char quote = row[q1];
                size_t q2 = row.find(quote, q1 + 1);
                if (q2 != std::string::npos && q2 > q1 + 1)
                    unlockAchievement(row.substr(q1 + 1, q2 - q1 - 1));
            }
        }
    }
    if (quiet || !report) return;
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
}

// ---------------------------------------------------------------------------
// Stable trace (golden tests)
// ---------------------------------------------------------------------------
bool Game::beginTrace(const std::string &path, std::string &error) {
    traceJson = true;
    if (path == "-") {
        traceOut = &std::cout;
        quiet = true;
        return true;
    }
    traceFile.open(path, std::ios::binary | std::ios::trunc);
    if (!traceFile) {
        traceJson = false;
        error = "cannot write trace file " + path;
        return false;
    }
    traceOut = &traceFile;
    return true;
}

void Game::traceMap() {
    if (!traceJson || !traceOut) return;
    std::string line = "{\"type\":\"map\",\"frame\":" + std::to_string(frameCount) +
                       ",\"map\":" + std::to_string(mapId);
    if (map) {
        line += ",\"name\":" + jsonQuote(map->displayName);
        line += ",\"width\":" + std::to_string(map->width);
        line += ",\"height\":" + std::to_string(map->height);
    }
    line += "}\n";
    *traceOut << line;
    if (traceOut == &std::cout) traceOut->flush();
}

void Game::traceCommand(const rpg::EventCommand &command, int eventId, int depth) {
    if (!traceJson || !traceOut) return;
    std::string line = "{\"type\":\"cmd\",\"frame\":" + std::to_string(frameCount) +
                       ",\"map\":" + std::to_string(mapId) +
                       ",\"event\":" + std::to_string(eventId) +
                       ",\"depth\":" + std::to_string(depth) +
                       ",\"code\":" + std::to_string(command.code) +
                       ",\"indent\":" + std::to_string(command.indent) + ",\"params\":[";
    for (size_t i = 0; i < command.parameters.size(); ++i) {
        if (i) line += ',';
        line += toJson(command.parameters[i], 0);
    }
    line += "]}\n";
    *traceOut << line;
    if (traceOut == &std::cout) traceOut->flush();
}

void Game::traceText(const std::string &text) {
    if (!traceJson || !traceOut) return;
    *traceOut << "{\"type\":\"text\",\"frame\":" << frameCount << ",\"map\":" << mapId
              << ",\"text\":" << jsonQuote(text) << "}\n";
    if (traceOut == &std::cout) traceOut->flush();
}

void Game::traceChoice(const std::vector<std::string> &options, int answer) {
    if (!traceJson || !traceOut) return;
    std::string line = "{\"type\":\"choice\",\"frame\":" + std::to_string(frameCount) +
                       ",\"map\":" + std::to_string(mapId) + ",\"options\":[";
    for (size_t i = 0; i < options.size(); ++i) {
        if (i) line += ',';
        line += jsonQuote(options[i]);
    }
    line += "],\"answer\":" + std::to_string(answer) + "}\n";
    *traceOut << line;
    if (traceOut == &std::cout) traceOut->flush();
}

void Game::traceScript(const std::string &code) {
    if (!traceJson || !traceOut) return;
    *traceOut << "{\"type\":\"script\",\"frame\":" << frameCount << ",\"map\":" << mapId
              << ",\"code\":" << jsonQuote(code) << "}\n";
    if (traceOut == &std::cout) traceOut->flush();
}

void Game::traceState(const std::string &phase) {
    if (!traceJson || !traceOut) return;
    std::string line = "{\"type\":\"state\",\"phase\":" + jsonQuote(phase) +
                       ",\"frame\":" + std::to_string(frameCount) +
                       ",\"map\":" + std::to_string(mapId) +
                       ",\"x\":" + std::to_string(playerX) +
                       ",\"y\":" + std::to_string(playerY) +
                       ",\"dir\":" + std::to_string(playerDir) +
                       ",\"steps\":" + std::to_string(steps) +
                       ",\"gold\":" + std::to_string(gold) + ",\"party\":[";
    for (size_t i = 0; i < party.size(); ++i) {
        if (i) line += ',';
        line += std::to_string(party[i]);
    }
    line += "],\"switches\":[";
    bool first = true;
    for (size_t i = 1; i < switches.size(); ++i) {
        if (!switches[i]) continue;
        if (!first) line += ',';
        first = false;
        line += std::to_string(i);
    }
    line += "],\"variables\":[";
    first = true;
    for (size_t i = 1; i < variables.size(); ++i) {
        if (variables[i] == 0) continue;
        if (!first) line += ',';
        first = false;
        line += "[" + std::to_string(i) + "," + std::to_string(variables[i]) + "]";
    }
    line += "],\"self_switches\":[";
    first = true;
    for (const auto &kv : selfSwitches) {
        if (!kv.second) continue;
        if (!first) line += ',';
        first = false;
        line += jsonQuote(kv.first);
    }
    line += "]}\n";
    *traceOut << line;
    if (traceOut == &std::cout) traceOut->flush();
}

bool Game::passable(int x, int y, int flag) const {
    if (!map) return false;
    if (x < 0 || y < 0 || x >= map->width || y >= map->height) return false;
    for (const RuntimeEvent &ev : events) {
        if (ev.x != x || ev.y != y) continue;
        if (ev.tileId == 0) continue;
        if (ev.priorityType > 0) continue;
        if (ev.through) continue;
        int p = db.system.passageFlag(ev.tileId);
        if ((p & 0x10) == 0x10) continue;
        if ((p & flag) == 0) return true;
        if ((p & flag) == flag) return false;
    }
    for (int layer = 2; layer >= 0; --layer) {
        int tileId = map->data.get(x, y, layer);
        int p = db.system.passageFlag(tileId);
        if ((p & 0x10) == 0x10) continue;
        if ((p & flag) == 0) return true;
        if ((p & flag) == flag) return false;
    }
    return false;
}

bool Game::playerPassable(int x, int y, int flag) const {
    for (const RuntimeEvent &ev : events) {
        if (ev.x != x || ev.y != y) continue;
        if (ev.tileId == 0 || ev.through) continue;
        // Only events drawn below the player can be walked over.
        if (ev.priorityType >= 1) return false;
    }
    return passable(x, y, flag);
}

void Game::movePlayer(int dir) {
    if (dir < 2 || !playerMovable()) return;
    if (mapInterp.running || messageOpen() || transferActive()) return;
    moveDirection(playerMv, playerX, playerY, playerDir, nullptr, dir, true);
}

bool Game::checkTouch() {
    // Game_Player#check_event_trigger_here: trigger 1 = player touch, 2 = event
    // touch, but only for events below the player (priority type not 1).
    // Start every match; the queued ones run when the current event ends.
    if (mapInterp.running) return false;
    bool found = false;
    for (RuntimeEvent &ev : events) {
        if ((ev.trigger == 1 || ev.trigger == 2) && ev.priorityType != 1 &&
            ev.x == playerX && ev.y == playerY) {
            startEvent(ev);
            found = true;
        }
    }
    return found;
}

void Game::checkAction() {
    // Game_Player#update_nonmoving: the action button boards or leaves a
    // vehicle first, then it checks trigger 0 events.
    if (mapInterp.running || playerMoving() || transferActive() || messageOpen()) return;
    if (!playerMovable()) return;
    for (RuntimeEvent &ev : events) {
        if (ev.trigger == 0 && ev.x == playerX && ev.y == playerY && ev.priorityType != 1)
            startEvent(ev);
    }
    if (mapInterp.running) return;
    int fx = playerX + dxOf(playerDir);
    int fy = playerY + dyOf(playerDir);
    bool found = false;
    for (RuntimeEvent &ev : events) {
        if (ev.trigger >= 0 && ev.trigger <= 2 && ev.x == fx && ev.y == fy &&
            ev.priorityType == 1) {
            startEvent(ev);
            found = true;
        }
    }
    if (!found && map) {
        int tileId = map->data.get(fx, fy, 0);
        int p = db.system.passageFlag(tileId);
        if ((p & 0x80) == 0x80) {
            int cx = fx + dxOf(playerDir), cy = fy + dyOf(playerDir);
            for (RuntimeEvent &ev : events) {
                if (ev.trigger >= 0 && ev.trigger <= 2 && ev.x == cx && ev.y == cy &&
                    ev.priorityType == 1) {
                    startEvent(ev);
                }
            }
        }
    }
}

void Game::rebuildEventIndex() {
    eventBuckets_.clear();
    eventIndexById_.clear();
    if (!map || map->width <= 0 || map->height <= 0) return;
    const size_t tiles = static_cast<size_t>(map->width) * static_cast<size_t>(map->height);
    eventBuckets_.assign(tiles, {});
    for (size_t i = 0; i < events.size(); ++i) {
        const RuntimeEvent &ev = events[i];
        if (ev.data) eventIndexById_[ev.data->id] = static_cast<int>(i);
        if (ev.x >= 0 && ev.y >= 0 && ev.x < map->width && ev.y < map->height)
            eventBuckets_[static_cast<size_t>(ev.y) * map->width + ev.x].push_back(
                static_cast<int>(i));
    }
}

void Game::reindexEventPosition(RuntimeEvent *ev, int oldX, int oldY) {
    if (!ev || !map || map->width <= 0 || map->height <= 0) return;
    const size_t tiles = static_cast<size_t>(map->width) * static_cast<size_t>(map->height);
    if (eventBuckets_.size() != tiles || events.empty() || ev < events.data() ||
        ev >= events.data() + events.size()) {
        rebuildEventIndex();
        return;
    }
    const size_t idx = static_cast<size_t>(ev - events.data());
    auto bucketFor = [&](int x, int y) -> std::vector<int> * {
        if (x < 0 || y < 0 || x >= map->width || y >= map->height) return nullptr;
        return &eventBuckets_[static_cast<size_t>(y) * map->width + x];
    };
    if (std::vector<int> *oldBucket = bucketFor(oldX, oldY)) {
        oldBucket->erase(std::remove(oldBucket->begin(), oldBucket->end(), static_cast<int>(idx)),
                         oldBucket->end());
    }
    if (std::vector<int> *newBucket = bucketFor(ev->x, ev->y))
        newBucket->push_back(static_cast<int>(idx));
}

RuntimeEvent *Game::eventById(int id) {
    auto it = eventIndexById_.find(id);
    if (it != eventIndexById_.end()) {
        const int idx = it->second;
        if (idx >= 0 && idx < static_cast<int>(events.size()))
            return &events[static_cast<size_t>(idx)];
    }
    // Fallback for an index not built yet (for example a hand-made event list).
    for (RuntimeEvent &ev : events)
        if (ev.data && ev.data->id == id) return &ev;
    return nullptr;
}

RuntimeEvent *Game::eventAt(int x, int y, int minPriority) {
    if (!map || map->width <= 0 || map->height <= 0) return nullptr;
    const size_t tiles = static_cast<size_t>(map->width) * static_cast<size_t>(map->height);
    if (eventBuckets_.size() == tiles && x >= 0 && y >= 0 && x < map->width &&
        y < map->height) {
        int best = -1;
        for (int idx : eventBuckets_[static_cast<size_t>(y) * map->width + x]) {
            if (idx < 0 || idx >= static_cast<int>(events.size())) continue;
            const RuntimeEvent &ev = events[static_cast<size_t>(idx)];
            if (ev.x == x && ev.y == y && ev.priorityType >= minPriority &&
                (best < 0 || idx < best))
                best = idx;
        }
        return best >= 0 ? &events[static_cast<size_t>(best)] : nullptr;
    }
    for (RuntimeEvent &ev : events)
        if (ev.x == x && ev.y == y && ev.priorityType >= minPriority) return &ev;
    return nullptr;
}

bool Game::characterPassable(const RuntimeEvent *self, int x, int y) const {
    if (!map || x < 0 || y < 0 || x >= map->width || y >= map->height) return false;
    if (self ? self->through : playerThrough) return true;
    const size_t tiles = static_cast<size_t>(map->width) * static_cast<size_t>(map->height);
    const std::vector<int> *bucket =
        eventBuckets_.size() == tiles
            ? &eventBuckets_[static_cast<size_t>(y) * map->width + x]
            : nullptr;
    auto visitBucket = [&](auto &&fn) {
        if (bucket) {
            for (int idx : *bucket) {
                if (idx < 0 || idx >= static_cast<int>(events.size())) continue;
                fn(events[static_cast<size_t>(idx)]);
            }
        } else {
            for (const RuntimeEvent &ev : events) fn(ev);
        }
    };
    if (!self) {
        // Player: events at priority 1 or higher block; lower ones do not.
        bool blocked = false;
        visitBucket([&](const RuntimeEvent &ev) {
            if (blocked || ev.erased || !ev.page || ev.through) return;
            if (ev.x == x && ev.y == y && ev.priorityType >= 1) blocked = true;
        });
        if (blocked) return false;
        return passable(x, y, 1);
    }
    if (!passable(x, y, 1)) return false;
    bool blocked = false;
    visitBucket([&](const RuntimeEvent &ev) {
        if (blocked || &ev == self || ev.erased || !ev.page || ev.through) return;
        if (ev.x == x && ev.y == y) blocked = true;
    });
    if (blocked) return false;
    if (self->priorityType == 1) {
        if (!playerMv.transparent && playerX == x && playerY == y) return false;
    }
    return true;
}

void Game::moveDirection(MoveState &mv, int &x, int &y, int &dir, RuntimeEvent *ev, int d,
                         bool turnOk) {
    const int oldX = x, oldY = y;
    int nx = x + dxOf(d);
    int ny = y + dyOf(d);
    if (characterPassable(ev, nx, ny)) {
        if (!mv.directionFix) {
            dir = d;
            mv.stopCount = 0;
        }
        x = nx;
        y = ny;
        mv.stopCount = 0;
        mv.moveFailed = false;
        if (!ev) ++steps;
        else reindexEventPosition(ev, oldX, oldY);
        return;
    }
    if (turnOk && !mv.directionFix) {
        dir = d;
        mv.stopCount = 0;
    }
    mv.moveFailed = true;
    if (!mapInterp.running) {
        if (!ev) {
            // Player touch and event touch fire when the player walks into
            // an event that blocks the way. Queue every matching event.
            for (RuntimeEvent &other : events) {
                if (other.erased || !other.page || other.through) continue;
                if ((other.trigger == 1 || other.trigger == 2) && other.priorityType == 1 &&
                    other.x == nx && other.y == ny) {
                    startEvent(other);
                }
            }
        } else if (ev->trigger == 2 && ev->priorityType == 1 && ev->mv.jumpCount == 0 &&
                   playerX == nx && playerY == ny) {
            startEvent(*ev);
        }
    }
}

void Game::jumpCharacter(MoveState &mv, int &x, int &y, int &dir, RuntimeEvent *ev, int dx, int dy) {
    // Game_Character#jump: face the long axis, move the grid position, and let
    // updateMoveState interpolate the drawn position in an arc.
    if (std::abs(dx) > std::abs(dy)) {
        if (!mv.directionFix) dir = dx < 0 ? 4 : 6;
    } else if (std::abs(dy) > std::abs(dx)) {
        if (!mv.directionFix) dir = dy < 0 ? 8 : 2;
    }
    const int oldX = x, oldY = y;
    x += dx;
    y += dy;
    if (ev) reindexEventPosition(ev, oldX, oldY);
    int distance = static_cast<int>(std::lround(std::sqrt(static_cast<double>(dx * dx + dy * dy))));
    mv.jumpPeak = std::max(1, 10 + distance - mv.moveSpeed);
    mv.jumpCount = mv.jumpPeak * 2;
    mv.stopCount = 0;
    if (!ev) ++steps;
}

void Game::updateMoveState(MoveState &mv, int &x, int &y, int &dir, RuntimeEvent *ev) {
    const bool dash = !ev && playerDashing();
    bool moving = mv.realX != x * 256 || mv.realY != y * 256;
    if (mv.jumpCount > 0) {
        --mv.jumpCount;
        mv.realX = (mv.realX * mv.jumpCount + x * 256) / (mv.jumpCount + 1);
        mv.realY = (mv.realY * mv.jumpCount + y * 256) / (mv.jumpCount + 1);
    } else if (moving) {
        int distance = 1 << mv.moveSpeed;
        if (dash) distance *= 2;
        int tx = x * 256, ty = y * 256;
        if (mv.realX < tx) mv.realX = std::min(mv.realX + distance, tx);
        else if (mv.realX > tx) mv.realX = std::max(mv.realX - distance, tx);
        if (mv.realY < ty) mv.realY = std::min(mv.realY + distance, ty);
        else if (mv.realY > ty) mv.realY = std::max(mv.realY - distance, ty);
        if (mv.walkAnime) mv.animeCount += 1.5;
        else if (mv.stepAnime) mv.animeCount += 1.0;
    } else {
        if (mv.stepAnime) mv.animeCount += 1.0;
        else if (mv.pattern != mv.originalPattern) mv.animeCount += 1.5;
        if (!(ev && ev->locked)) ++mv.stopCount;
    }

    bool stopped = mv.jumpCount == 0 && mv.realX == x * 256 && mv.realY == y * 256;
    if (mv.waitCount > 0) {
        --mv.waitCount;
    } else if (stopped) {
        if (mv.routeForcing) {
            processMoveRoute(mv, x, y, dir, ev);
        } else if (!(ev && ev->locked) && mv.stopCount > 30 * (5 - mv.moveFrequency)) {
            if (mv.moveType == 3) {
                processMoveRoute(mv, x, y, dir, ev);
            } else if (mv.moveType == 1) {
                // Game_Character#move_type_random
                int r = rubyRandInt(6);
                static const int dirs[4] = {2, 4, 6, 8};
                if (r <= 1) moveDirection(mv, x, y, dir, ev, dirs[rubyRandInt(4)], false);
                else if (r <= 4) moveDirection(mv, x, y, dir, ev, dir, false);
                else mv.stopCount = 0;
            } else if (mv.moveType == 2) {
                // Game_Character#move_type_toward_player
                int sx = x - playerX, sy = y - playerY;
                auto toward = [&](bool away) {
                    if (sx == 0 && sy == 0) return;
                    if (std::abs(sx) > std::abs(sy)) {
                        int d = away ? (sx > 0 ? 6 : 4) : (sx > 0 ? 4 : 6);
                        moveDirection(mv, x, y, dir, ev, d, true);
                        if (mv.moveFailed && sy != 0) {
                            int d2 = away ? (sy > 0 ? 2 : 8) : (sy > 0 ? 8 : 2);
                            moveDirection(mv, x, y, dir, ev, d2, true);
                        }
                    } else {
                        int d = away ? (sy > 0 ? 2 : 8) : (sy > 0 ? 8 : 2);
                        moveDirection(mv, x, y, dir, ev, d, true);
                        if (mv.moveFailed && sx != 0) {
                            int d2 = away ? (sx > 0 ? 6 : 4) : (sx > 0 ? 4 : 6);
                            moveDirection(mv, x, y, dir, ev, d2, true);
                        }
                    }
                };
                if (std::abs(sx) + std::abs(sy) >= 20) {
                    static const int dirs[4] = {2, 4, 6, 8};
                    moveDirection(mv, x, y, dir, ev, dirs[rubyRandInt(4)], false);
                } else {
                    int r = rubyRandInt(6);
                    if (r <= 3) toward(false);
                    else if (r == 4) {
                        static const int dirs[4] = {2, 4, 6, 8};
                        moveDirection(mv, x, y, dir, ev, dirs[rubyRandInt(4)], false);
                    } else moveDirection(mv, x, y, dir, ev, dir, false);
                }
            }
        }
    }

    // Game_Character#update_animation: dashing counts as one speed level.
    int animSpeed = mv.moveSpeed + (dash ? 1 : 0);
    if (mv.animeCount > 18 - animSpeed * 2) {
        if (!mv.stepAnime && mv.stopCount > 0) mv.pattern = mv.originalPattern;
        else mv.pattern = (mv.pattern + 1) % 4;
        mv.animeCount = 0;
    }
}

static rpg::AudioRef audioRefFromValue(const VPtr &v) {
    rpg::AudioRef ref;
    if (!v || v->type != Value::OBJECT) return ref;
    ref.name = ivStr(v, "@name");
    ref.volume = ivInt(v, "@volume", 80);
    ref.pitch = ivInt(v, "@pitch", 100);
    return ref;
}

void Game::processMoveRoute(MoveState &mv, int &x, int &y, int &dir, RuntimeEvent *ev) {
    if (mv.jumpCount > 0 || mv.realX != x * 256 || mv.realY != y * 256) return;
    if (mv.routeIndex < 0) mv.routeIndex = 0;
    if (mv.routeIndex >= static_cast<int>(mv.route.list.size())) {
        if (mv.route.repeat) {
            mv.routeIndex = 0;
        } else if (mv.routeForcing) {
            mv.routeForcing = false;
            if (mv.hasSavedRoute) {
                mv.route = mv.savedRoute;
                mv.routeIndex = mv.savedRouteIndex;
                mv.hasSavedRoute = false;
            } else {
                mv.route = rpg::MoveRoute{};
                mv.routeIndex = 0;
            }
        }
        return;
    }
    const rpg::MoveCommand &mc = mv.route.list[mv.routeIndex];
    if (mc.code == 0) {
        if (mv.route.repeat) {
            mv.routeIndex = 0;
        } else if (mv.routeForcing) {
            mv.routeForcing = false;
            if (mv.hasSavedRoute) {
                mv.route = mv.savedRoute;
                mv.routeIndex = mv.savedRouteIndex;
                mv.hasSavedRoute = false;
            } else {
                mv.route = rpg::MoveRoute{};
                mv.routeIndex = 0;
            }
        }
        return;
    }
    mv.moveFailed = false;
    auto arg = [&](size_t k, int def = 0) -> int {
        if (k >= mc.parameters.size() || !mc.parameters[k]) return def;
        const VPtr &p = mc.parameters[k];
        if (p->type == Value::INT) return static_cast<int>(p->i);
        return def;
    };
    auto argStr = [&](size_t k) -> std::string {
        if (k >= mc.parameters.size() || !mc.parameters[k]) return "";
        return mc.parameters[k]->s;
    };
    auto face = [&](int d) {
        if (!mv.directionFix && d >= 2) {
            dir = d;
            mv.stopCount = 0;
        }
    };
    auto randomDir = [&]() -> int {
        static const int dirs[4] = {2, 4, 6, 8};
        return dirs[rubyRandInt(4)];
    };
    auto toward = [&](bool away, bool move) {
        int sx = x - playerX, sy = y - playerY;
        if (sx == 0 && sy == 0) return;
        int d;
        if (std::abs(sx) > std::abs(sy)) d = away ? (sx > 0 ? 6 : 4) : (sx > 0 ? 4 : 6);
        else d = away ? (sy > 0 ? 2 : 8) : (sy > 0 ? 8 : 2);
        if (move) {
            moveDirection(mv, x, y, dir, ev, d, true);
            if (mv.moveFailed) {
                int sx2 = x - playerX, sy2 = y - playerY;
                if (std::abs(sx2) > std::abs(sy2)) {
                    if (sy2 != 0)
                        moveDirection(mv, x, y, dir, ev,
                                      away ? (sy2 > 0 ? 2 : 8) : (sy2 > 0 ? 8 : 2), true);
                } else if (sx2 != 0) {
                    moveDirection(mv, x, y, dir, ev,
                                  away ? (sx2 > 0 ? 6 : 4) : (sx2 > 0 ? 4 : 6), true);
                }
            }
        } else {
            face(d);
        }
    };
    auto diagonal = [&](int horizontal, int vertical) {
        int h = horizontal < 0 ? 4 : 6;
        int v = vertical < 0 ? 8 : 2;
        if (!mv.directionFix) {
            if (dir == opposite(h)) dir = h;
            else if (dir == opposite(v)) dir = v;
        }
        const int oldX = x, oldY = y;
        bool ok = (characterPassable(ev, x, y + vertical) &&
                   characterPassable(ev, x + horizontal, y + vertical)) ||
                  (characterPassable(ev, x + horizontal, y) &&
                   characterPassable(ev, x + horizontal, y + vertical));
        if (ok) {
            x += horizontal;
            y += vertical;
            if (ev) reindexEventPosition(ev, oldX, oldY);
            mv.stopCount = 0;
            mv.moveFailed = false;
            if (!ev) ++steps;
        } else {
            mv.moveFailed = true;
        }
    };

    switch (mc.code) {
    case 1: moveDirection(mv, x, y, dir, ev, 2, true); break;
    case 2: moveDirection(mv, x, y, dir, ev, 4, true); break;
    case 3: moveDirection(mv, x, y, dir, ev, 6, true); break;
    case 4: moveDirection(mv, x, y, dir, ev, 8, true); break;
    case 5: diagonal(-1, 1); break;
    case 6: diagonal(1, 1); break;
    case 7: diagonal(-1, -1); break;
    case 8: diagonal(1, -1); break;
    case 9: moveDirection(mv, x, y, dir, ev, randomDir(), false); break;
    case 10: toward(false, true); break;
    case 11: toward(true, true); break;
    case 12: moveDirection(mv, x, y, dir, ev, dir, false); break;
    case 13: {
        bool saved = mv.directionFix;
        mv.directionFix = true;
        moveDirection(mv, x, y, dir, ev, opposite(dir), false);
        mv.directionFix = saved;
        break;
    }
    case 14: jumpCharacter(mv, x, y, dir, ev, arg(0), arg(1)); break;
    case 15: mv.waitCount = std::max(0, arg(0) - 1); break;
    case 16: face(2); break;
    case 17: face(4); break;
    case 18: face(6); break;
    case 19: face(8); break;
    case 20:
        face(dir == 2 ? 4 : dir == 4 ? 8 : dir == 8 ? 6 : 2);
        break;
    case 21:
        face(dir == 2 ? 6 : dir == 6 ? 8 : dir == 8 ? 4 : 2);
        break;
    case 22: face(opposite(dir)); break;
    case 23:
        if (rubyRandInt(2))
            face(dir == 2 ? 4 : dir == 4 ? 8 : dir == 8 ? 6 : 2);
        else
            face(dir == 2 ? 6 : dir == 6 ? 8 : dir == 8 ? 4 : 2);
        break;
    case 24: {
        static const int dirs[4] = {8, 6, 4, 2};
        face(dirs[rubyRandInt(4)]);
        break;
    }
    case 25: toward(false, false); break;
    case 26: toward(true, false); break;
    case 27:
        if (arg(0) >= 0 && arg(0) < static_cast<int>(switches.size())) switches[arg(0)] = true;
        needRefresh = true;
        break;
    case 28:
        if (arg(0) >= 0 && arg(0) < static_cast<int>(switches.size())) switches[arg(0)] = false;
        needRefresh = true;
        break;
    case 29: mv.moveSpeed = arg(0, mv.moveSpeed); break;
    case 30: mv.moveFrequency = arg(0, mv.moveFrequency); break;
    case 31: mv.walkAnime = true; break;
    case 32: mv.walkAnime = false; break;
    case 33: mv.stepAnime = true; break;
    case 34: mv.stepAnime = false; break;
    case 35: mv.directionFix = true; break;
    case 36: mv.directionFix = false; break;
    case 37: if (ev) ev->through = true; else playerThrough = true; break;
    case 38: if (ev) ev->through = false; else playerThrough = false; break;
    case 39: mv.transparent = true; break;
    case 40: mv.transparent = false; break;
    case 41:
        mv.hasGraphic = true;
        mv.graphicName = argStr(0);
        mv.graphicIndex = arg(1);
        break;
    case 42: mv.opacity = std::max(0, std::min(255, arg(0, 255))); break;
    case 43: mv.blendType = arg(0); break;
    case 44: {
        rpg::AudioRef ref = mc.parameters.empty() ? rpg::AudioRef{} : audioRefFromValue(mc.parameters[0]);
        playSound("SE", ref, false);
        break;
    }
    case 45: script(mc.parameters.empty() ? "" : argStr(0)); break;
    default: break;
    }
    if (!mv.route.skippable && mv.moveFailed) return;
    ++mv.routeIndex;
}

bool Game::routeForcingAt(int target, int callerEventId) const {
    if (target == -1) return playerMv.routeForcing;
    RuntimeEvent *ev = const_cast<Game *>(this)->eventById(target == 0 ? callerEventId : target);
    return ev && ev->mv.routeForcing;
}

void Game::forceMoveRoute(int target, int callerEventId, const rpg::MoveRoute &route) {
    RuntimeEvent *ev = nullptr;
    MoveState *mv = nullptr;
    int *x = nullptr, *y = nullptr, *dir = nullptr;
    if (target == -1) {
        mv = &playerMv;
        x = &playerX;
        y = &playerY;
        dir = &playerDir;
    } else {
        ev = eventById(target == 0 ? callerEventId : target);
        if (!ev) return;
        mv = &ev->mv;
        x = &ev->x;
        y = &ev->y;
        dir = &ev->dir;
    }
    if (!mv->routeForcing) {
        mv->savedRoute = mv->route;
        mv->savedRouteIndex = mv->routeIndex;
        mv->hasSavedRoute = true;
    }
    mv->route = route;
    mv->routeIndex = 0;
    mv->routeForcing = true;
    mv->waitCount = 0;
    processMoveRoute(*mv, *x, *y, *dir, ev);
}

void Game::printStatus() const {
    std::printf("map %d \"%s\" (%dx%d) pos (%d,%d) dir %d  party:", mapId,
                map ? map->displayName.c_str() : "?", map ? map->width : 0,
                map ? map->height : 0, playerX, playerY, playerDir);
    for (int id : party) {
        const rpg::Actor *a = db.actor(id);
        std::printf(" %s", a ? a->name.c_str() : "?");
    }
    std::printf("  gold %d  steps %d\n", gold, steps);
}

// ASCII view of the tiles around the player. Events show as digits.
void Game::printMapView() const {
    if (!map) return;
    const int r = 4;
    for (int y = playerY - r; y <= playerY + r; ++y) {
        std::string line;
        for (int x = playerX - r; x <= playerX + r; ++x) {
            char c = ' ';
            if (x < 0 || y < 0 || x >= map->width || y >= map->height) c = '.';
            else {
                bool blocked = !playerPassable(x, y);
                c = blocked ? '#' : '.';
                for (auto &ev : events) {
                    if (ev.x == x && ev.y == y && ev.tileId != 0) c = 'E';
                }
                if (map->data.get(x, y, 2) == 0 && map->data.get(x, y, 1) == 0 &&
                    map->data.get(x, y, 0) == 0) c = ' ';
            }
            if (x == playerX && y == playerY) c = '@';
            line += c;
        }
        std::printf("%s\n", line.c_str());
    }
}

} // namespace game
