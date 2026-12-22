#include "rpg.h"

#include <algorithm>
#include <cstdio>
#include <sys/stat.h>

namespace rpg {

// ---------------------------------------------------------------------------
// Table
// ---------------------------------------------------------------------------
static int32_t readI32(const std::vector<uint8_t> &b, size_t &p) {
    if (p + 4 > b.size()) return 0;
    uint32_t v = uint32_t(b[p]) | (uint32_t(b[p + 1]) << 8) |
                 (uint32_t(b[p + 2]) << 16) | (uint32_t(b[p + 3]) << 24);
    p += 4;
    return static_cast<int32_t>(v);
}
static int16_t readI16(const std::vector<uint8_t> &b, size_t &p) {
    if (p + 2 > b.size()) return 0;
    uint16_t v = uint16_t(b[p]) | (uint16_t(b[p + 1]) << 8);
    p += 2;
    return static_cast<int16_t>(v);
}

Table Table::fromValue(const VPtr &v) {
    Table t;
    if (!v || v->type != Value::USERDEF || v->bytes.size() < 20) return t;
    const auto &b = v->bytes;
    size_t p = 0;
    t.dim = readI32(b, p);
    t.xsize = readI32(b, p);
    t.ysize = readI32(b, p);
    t.zsize = readI32(b, p);
    // RGSS2 stores the element count before the data.
    size_t countPos = p;
    int32_t declared = readI32(b, p);

    long long want = 0;
    if (t.dim == 1) want = t.xsize;
    else if (t.dim == 2) want = 1LL * t.xsize * t.ysize;
    else want = 1LL * t.xsize * t.ysize * t.zsize;

    long long available = static_cast<long long>((b.size() - p) / 2);
    long long n = declared;
    if (n < 0 || n > available) n = want;
    if (n > available) n = available;
    if (declared == want && want <= available) n = declared;
    t.data.reserve(static_cast<size_t>(n));
    for (long long k = 0; k < n; ++k) t.data.push_back(readI16(b, p));
    (void)countPos;
    if (t.dim < 1) t.dim = 1;
    return t;
}

int Table::get(int x, int y, int z) const {
    long long index;
    if (dim == 1) index = x;
    else if (dim == 2) index = static_cast<long long>(y) * xsize + x;
    else index = (static_cast<long long>(z) * ysize + y) * xsize + x;
    if (index < 0 || index >= static_cast<long long>(data.size())) return 0;
    return data[static_cast<size_t>(index)];
}

// ---------------------------------------------------------------------------
// EventCommand helpers
// ---------------------------------------------------------------------------
int EventCommand::i(size_t k, int def) const {
    if (k >= parameters.size()) return def;
    const VPtr &v = parameters[k];
    if (!v) return def;
    if (v->type == Value::INT || v->type == Value::BIGNUM) return static_cast<int>(v->i);
    if (v->type == Value::FLOAT) return static_cast<int>(v->f);
    if (v->type == Value::BOOL) return v->b ? 1 : 0;
    return def;
}
long long EventCommand::ll(size_t k, long long def) const {
    if (k >= parameters.size() || !parameters[k]) return def;
    const VPtr &v = parameters[k];
    if (v->type == Value::INT || v->type == Value::BIGNUM) return v->i;
    return def;
}
std::string EventCommand::s(size_t k, const std::string &def) const {
    if (k >= parameters.size() || !parameters[k]) return def;
    const VPtr &v = parameters[k];
    if (v->type == Value::STR) return v->s;
    return def;
}
VPtr EventCommand::v(size_t k) const {
    return k < parameters.size() ? parameters[k] : nullptr;
}

AudioRef EventCommand::audio(size_t k) const {
    AudioRef ref;
    VPtr v = this->v(k);
    if (!v || !v->isObj()) return ref;
    ref.name = ivStr(v, "@name");
    ref.volume = ivInt(v, "@volume", 100);
    ref.pitch = ivInt(v, "@pitch", 100);
    return ref;
}

// ---------------------------------------------------------------------------
// Loading helpers
// ---------------------------------------------------------------------------
static std::vector<int> ints(const VPtr &v, const char *name) {
    return ivIntArr(v, name);
}

static std::vector<EventCommand> loadCommands(const VPtr &v, const char *name) {
    std::vector<EventCommand> out;
    for (const VPtr &e : ivArr(v, name)) {
        if (!e) continue;
        EventCommand c;
        c.code = ivInt(e, "@code");
        c.indent = ivInt(e, "@indent");
        VPtr a = ivGet(e, "@parameters");
        if (a && a->type == Value::ARRAY) c.parameters = a->items;
        out.push_back(std::move(c));
    }
    return out;
}

static MoveRoute loadMoveRoute(const VPtr &v) {
    MoveRoute r;
    r.repeat = ivBool(v, "@repeat");
    r.skippable = ivBool(v, "@skippable");
    r.wait = ivBool(v, "@wait");
    for (const VPtr &e : ivArr(v, "@list")) {
        if (!e) continue;
        MoveCommand c;
        c.code = ivInt(e, "@code");
        VPtr a = ivGet(e, "@parameters");
        if (a && a->type == Value::ARRAY) c.parameters = a->items;
        r.list.push_back(std::move(c));
    }
    return r;
}

static PageCondition loadCondition(const VPtr &v) {
    PageCondition c;
    c.switch1Valid = ivBool(v, "@switch1_valid");
    c.switch2Valid = ivBool(v, "@switch2_valid");
    c.variableValid = ivBool(v, "@variable_valid");
    c.selfSwitchValid = ivBool(v, "@self_switch_valid");
    c.switch1Id = ivInt(v, "@switch1_id", 1);
    c.switch2Id = ivInt(v, "@switch2_id", 1);
    c.variableId = ivInt(v, "@variable_id", 1);
    c.variableValue = ivInt(v, "@variable_value", 0);
    std::string ch = ivStr(v, "@self_switch_ch", "A");
    c.selfSwitchCh = ch.empty() ? 'A' : ch[0];
    return c;
}

static EventPage loadPage(const VPtr &v) {
    EventPage p;
    VPtr cond = ivGet(v, "@condition");
    if (cond) p.condition = loadCondition(cond);
    p.trigger = ivInt(v, "@trigger");
    p.stepAnime = ivBool(v, "@step_anime");
    p.moveFrequency = ivInt(v, "@move_frequency", 3);
    p.priorityType = ivInt(v, "@priority_type");
    p.walkAnime = ivBool(v, "@walk_anime");
    p.moveSpeed = ivInt(v, "@move_speed", 3);
    p.through = ivBool(v, "@through");
    p.directionFix = ivBool(v, "@direction_fix");
    p.moveType = ivInt(v, "@move_type");
    p.list = loadCommands(v, "@list");
    VPtr mr = ivGet(v, "@move_route");
    if (mr) p.moveRoute = loadMoveRoute(mr);
    VPtr g = ivGet(v, "@graphic");
    if (g) {
        p.direction = ivInt(g, "@direction", 2);
        p.pattern = ivInt(g, "@pattern");
        p.characterName = ivStr(g, "@character_name");
        p.characterIndex = ivInt(g, "@character_index");
        p.tileId = ivInt(g, "@tile_id");
    }
    return p;
}

static EventData loadEvent(const VPtr &v, int id) {
    EventData e;
    e.id = id;
    e.x = ivInt(v, "@x");
    e.y = ivInt(v, "@y");
    e.name = ivStr(v, "@name");
    for (const VPtr &p : ivArr(v, "@pages")) {
        if (p) e.pages.push_back(loadPage(p));
    }
    return e;
}

static MapData loadMap(const VPtr &v, int id) {
    MapData m;
    m.id = id;
    m.width = ivInt(v, "@width");
    m.height = ivInt(v, "@height");
    m.scrollType = ivInt(v, "@scroll_type");
    m.encounterStep = ivInt(v, "@encounter_step", 30);
    m.disableDashing = ivBool(v, "@disable_dashing");
    m.displayName = ivStr(v, "@display_name");
    auto audioRef = [](const VPtr &a) {
        AudioRef ref;
        if (!a || !a->isObj()) return ref;
        ref.name = ivStr(a, "@name");
        ref.volume = ivInt(a, "@volume", 100);
        ref.pitch = ivInt(a, "@pitch", 100);
        return ref;
    };
    m.bgm = audioRef(ivGet(v, "@bgm"));
    m.bgs = audioRef(ivGet(v, "@bgs"));
    m.autoplayBgm = ivBool(v, "@autoplay_bgm");
    m.autoplayBgs = ivBool(v, "@autoplay_bgs");
    m.parallaxName = ivStr(v, "@parallax_name");
    m.parallaxShow = ivBool(v, "@parallax_show");
    m.parallaxLoopX = ivBool(v, "@parallax_loop_x");
    m.parallaxLoopY = ivBool(v, "@parallax_loop_y");
    m.parallaxSx = ivInt(v, "@parallax_sx");
    m.parallaxSy = ivInt(v, "@parallax_sy");
    m.data = Table::fromValue(ivGet(v, "@data"));
    VPtr events = ivGet(v, "@events");
    if (events && events->type == Value::HASH) {
        for (auto &kv : events->pairs) {
            if (!kv.first || kv.first->type != Value::INT) continue;
            int eid = static_cast<int>(kv.first->i);
            m.events[eid] = loadEvent(kv.second, eid);
            m.eventOrder.push_back(eid);
        }
    }
    return m;
}

static bool fileExists(const std::string &p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0;
}

std::string Database::mapFileName(int id) const {
    char buf[32];
    std::snprintf(buf, sizeof buf, "/Map%03d.rvdata", id);
    return dir_ + buf;
}

bool Database::load(const std::string &dir, std::string &error) {
    dir_ = dir;
    auto fail = [&](const std::string &what) {
        error = what;
        return false;
    };
    try {
        // --- simple type lists -------------------------------------------------
        VPtr va = marshalLoadFile(dir + "/Actors.rvdata");
        for (const VPtr &o : va->items) {
            if (!o || o->type != Value::OBJECT) { actors.push_back(Actor{}); continue; }
            Actor a;
            a.id = ivInt(o, "@id");
            a.name = ivStr(o, "@name");
            a.characterName = ivStr(o, "@character_name");
            a.characterIndex = ivInt(o, "@character_index");
            a.faceName = ivStr(o, "@face_name");
            a.faceIndex = ivInt(o, "@face_index");
            actors.push_back(std::move(a));
        }

        VPtr van = marshalLoadFile(dir + "/Animations.rvdata");
        // The data array has an empty slot at index 0; keep that slot so the
        // vector index equals the animation ID.
        for (const VPtr &o : van->items) {
            if (!o || o->type != Value::OBJECT) { animations.push_back(Animation{}); continue; }
            Animation a;
            a.id = ivInt(o, "@id");
            a.name = ivStr(o, "@name");
            a.animation1Name = ivStr(o, "@animation1_name");
            a.animation2Name = ivStr(o, "@animation2_name");
            a.animation1Hue = ivInt(o, "@animation1_hue");
            a.animation2Hue = ivInt(o, "@animation2_hue");
            a.position = ivInt(o, "@position", 1);
            a.frameMax = ivInt(o, "@frame_max");
            for (const VPtr &fr : ivArr(o, "@frames")) {
                Animation::Frame frame;
                if (fr && fr->type == Value::OBJECT) {
                    Table cells = Table::fromValue(ivGet(fr, "@cell_data"));
                    int count = std::min(cells.xsize, 16);
                    for (int i = 0; i < count; ++i) {
                        Animation::Cell cell;
                        cell.pattern = cells.get(i, 0);
                        if (cell.pattern < 0) continue;   // unused cell slot
                        cell.x = cells.get(i, 1);
                        cell.y = cells.get(i, 2);
                        cell.zoom = cells.get(i, 3);
                        cell.angle = cells.get(i, 4);
                        cell.flip = cells.get(i, 5);
                        cell.opacity = cells.get(i, 6);
                        cell.blend = cells.get(i, 7);
                        frame.cells.push_back(cell);
                    }
                }
                a.frames.push_back(std::move(frame));
            }
            for (const VPtr &tm : ivArr(o, "@timings")) {
                if (!tm || tm->type != Value::OBJECT) continue;
                // Every timing in this game's data has flash_scope 0 (no
                // flash), so only the frame and its sound are kept.
                Animation::Timing t;
                t.frame = ivInt(tm, "@frame");
                VPtr se = ivGet(tm, "@se");
                if (se && se->type == Value::OBJECT) {
                    t.se.name = ivStr(se, "@name");
                    t.se.volume = ivInt(se, "@volume", 100);
                    t.se.pitch = ivInt(se, "@pitch", 100);
                }
                a.timings.push_back(t);
            }
            animations.push_back(std::move(a));
        }

        VPtr vce = marshalLoadFile(dir + "/CommonEvents.rvdata");
        // The empty index 0 slot is kept so common event IDs and vector
        // indices match.
        for (const VPtr &o : vce->items) {
            if (!o || o->type != Value::OBJECT) { commonEvents.push_back(CommonEvent{}); continue; }
            CommonEvent c;
            c.id = ivInt(o, "@id");
            c.name = ivStr(o, "@name");
            c.trigger = ivInt(o, "@trigger");
            c.switchId = ivInt(o, "@switch_id", 1);
            c.list = loadCommands(o, "@list");
            commonEvents.push_back(std::move(c));
        }

        // --- system ------------------------------------------------------------
        VPtr vsy = marshalLoadFile(dir + "/System.rvdata");
        system.gameTitle = ivStr(vsy, "@game_title");
        system.startMapId = ivInt(vsy, "@start_map_id", 1);
        system.versionId = ivInt(vsy, "@version_id", 0);
        system.startX = ivInt(vsy, "@start_x");
        system.startY = ivInt(vsy, "@start_y");
        system.partyMembers = ints(vsy, "@party_members");
        system.switchNames = ivStrArr(vsy, "@switches");
        system.variableNames = ivStrArr(vsy, "@variables");
        system.passages = Table::fromValue(ivGet(vsy, "@passages"));
        if (VPtr a = ivGet(vsy, "@title_bgm"); a && a->isObj()) {
            system.titleBgm.name = ivStr(a, "@name");
            system.titleBgm.volume = ivInt(a, "@volume", 100);
            system.titleBgm.pitch = ivInt(a, "@pitch", 100);
        }
        if (VPtr terms = ivGet(vsy, "@terms"); terms && terms->isObj()) {
            if (std::string t = ivStr(terms, "@new_game"); !t.empty()) system.newGameLabel = t;
            if (std::string t = ivStr(terms, "@continue"); !t.empty()) system.continueLabel = t;
            if (std::string t = ivStr(terms, "@shutdown"); !t.empty()) system.shutdownLabel = t;
        }

        // --- map infos ---------------------------------------------------------
        VPtr vmi = marshalLoadFile(dir + "/MapInfos.rvdata");
        if (vmi && vmi->type == Value::HASH) {
            for (auto &kv : vmi->pairs) {
                if (!kv.first || kv.first->type != Value::INT || !kv.second) continue;
                MapInfo mi;
                mi.id = static_cast<int>(kv.first->i);
                mi.name = ivStr(kv.second, "@name");
                mi.parentId = ivInt(kv.second, "@parent_id");
                mi.order = ivInt(kv.second, "@order");
                mi.expanded = ivBool(kv.second, "@expanded");
                mapInfos[mi.id] = mi;
            }
        }
    } catch (const std::exception &e) {
        return fail(e.what());
    }
    return true;
}

const MapData *Database::map(int id) {
    if (id <= 0) return nullptr;
    auto loaded = mapLoaded_.find(id);
    if (loaded != mapLoaded_.end()) {
        if (!loaded->second) return nullptr;
        auto it = maps_.find(id);
        return it != maps_.end() ? &it->second : nullptr;
    }
    const std::string path = mapFileName(id);
    if (!fileExists(path)) {
        mapLoaded_[id] = false;
        return nullptr;
    }
    try {
        VPtr v = marshalLoadFile(path);
        MapData m = loadMap(v, id);
        m.id = id;
        const MapInfo *mi = mapInfos.count(id) ? &mapInfos[id] : nullptr;
        if (mi && !mi->name.empty()) m.displayName = mi->name;
        maps_[id] = std::move(m);
        mapLoaded_[id] = true;
        return &maps_[id];
    } catch (const std::exception &e) {
        std::fprintf(stderr, "rmvx: cannot load map %d: %s\n", id, e.what());
        mapLoaded_[id] = false;
        return nullptr;
    }
}

void Database::releaseMapsExcept(int keepId) {
    for (auto it = mapLoaded_.begin(); it != mapLoaded_.end();) {
        if (it->first == keepId) {
            ++it;
            continue;
        }
        maps_.erase(it->first);
        it = mapLoaded_.erase(it);
    }
}

} // namespace rpg
