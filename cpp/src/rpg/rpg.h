// RPG Maker VX (RGSS2) game database, decoded from the original .rvdata files.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "rgss/marshal.h"

namespace rpg {

// RGSS Table: 1..3 dimensional table of 16-bit values.
struct Table {
    int dim = 0, xsize = 0, ysize = 0, zsize = 0;
    std::vector<int> data;
    static Table fromValue(const VPtr &v);
    int get(int x, int y = 0, int z = 0) const;
    bool empty() const { return data.empty(); }
};

struct Actor {
    int id = 0;
    std::string name, characterName, faceName;
    int characterIndex = 0, faceIndex = 0;
};

// An RPG::BGM / BGS / ME / SE value (name, volume, pitch).
struct AudioRef {
    std::string name;
    int volume = 100, pitch = 100;
    bool empty() const { return name.empty(); }
};

struct EventCommand {
    int code = 0, indent = 0;
    std::vector<VPtr> parameters;
    int i(size_t k, int def = 0) const;
    long long ll(size_t k, long long def = 0) const;
    std::string s(size_t k, const std::string &def = "") const;
    VPtr v(size_t k) const;
    AudioRef audio(size_t k) const;   // parameter k as an audio value
};

struct MoveCommand { int code = 0; std::vector<VPtr> parameters; };

struct MoveRoute {
    bool repeat = false, skippable = false, wait = false;
    std::vector<MoveCommand> list;
};

struct PageCondition {
    bool switch1Valid = false, switch2Valid = false;
    bool variableValid = false, selfSwitchValid = false;
    int switch1Id = 1, switch2Id = 1, variableId = 1, variableValue = 0;
    char selfSwitchCh = 'A';
};

struct EventPage {
    PageCondition condition;
    std::string characterName;
    int characterIndex = 0, tileId = 0, direction = 2, pattern = 0;
    bool directionFix = false, walkAnime = true, stepAnime = false, through = false;
    int priorityType = 0, moveType = 0, moveSpeed = 3, moveFrequency = 3, trigger = 0;
    MoveRoute moveRoute;
    std::vector<EventCommand> list;
};

struct EventData {
    int id = 0, x = 0, y = 0;
    std::string name;
    std::vector<EventPage> pages;
};

struct MapData {
    int id = 0, width = 0, height = 0;
    int scrollType = 0, encounterStep = 30;
    bool disableDashing = false;
    Table data;
    std::map<int, EventData> events;
    // Event IDs in the order they appear in the map file's @events hash.
    // Ruby 1.8 keeps hash keys in bucket order, and Game_Map iterates that
    // order when it creates and updates events.
    std::vector<int> eventOrder;
    std::string displayName;
    // RPG Maker VX maps carry their own background music and parallax.
    AudioRef bgm, bgs;
    bool autoplayBgm = false, autoplayBgs = false;
    std::string parallaxName;
    bool parallaxShow = false, parallaxLoopX = false, parallaxLoopY = false;
    int parallaxSx = 0, parallaxSy = 0;
};

// RPG Maker VX animation. Each animation uses one or two graphic files.
// A frame holds up to 16 cells; the cell fields follow the VX cell_data
// columns: pattern, x, y, zoom, angle, flip, opacity, blend.
struct Animation {
    struct Cell {
        int pattern = -1, x = 0, y = 0, zoom = 100, angle = 0, flip = 0;
        int opacity = 255, blend = 0;
    };
    struct Frame { std::vector<Cell> cells; };
    struct Timing { int frame = 0; AudioRef se; };
    int id = 0;
    std::string name;
    std::string animation1Name, animation2Name;
    int animation1Hue = 0, animation2Hue = 0;
    int position = 1, frameMax = 0;
    std::vector<Frame> frames;
    std::vector<Timing> timings;
};

struct MapInfo {
    int id = 0, parentId = 0, order = 0;
    std::string name;
    bool expanded = false;
};

struct CommonEvent {
    int id = 0, trigger = 0, switchId = 1;
    std::string name;
    std::vector<EventCommand> list;
};

struct SystemData {
    std::string gameTitle;
    std::vector<int> partyMembers;
    std::vector<std::string> switchNames, variableNames;
    int startMapId = 1, startX = 0, startY = 0;
    int versionId = 0;         // @version_id; save files from other versions reset the map
    Table passages;            // tile passability flags, 8192 entries
    int passageFlag(int tileId) const { return passages.get(tileId); }
    AudioRef titleBgm;
    // Title menu labels (System.rvdata @terms).
    std::string newGameLabel = "New Game", continueLabel = "Continue", shutdownLabel = "Shutdown";
};

// Loads every data file of a game folder on demand.
class Database {
public:
    bool load(const std::string &dir, std::string &error);

    const std::string &dir() const { return dir_; }

    std::vector<Actor> actors;          // index 0 unused
    std::vector<CommonEvent> commonEvents;   // index 0 unused
    std::vector<Animation> animations;  // index 0 unused
    std::map<int, MapInfo> mapInfos;
    SystemData system;

    const Actor *actor(int id) const { return at(actors, id); }
    const CommonEvent *commonEvent(int id) const { return at(commonEvents, id); }
    const Animation *animation(int id) const { return at(animations, id); }

    // Maps are loaded the first time they are used. releaseMapsExcept frees
    // cached maps other than keepId so the game holds only the map it needs,
    // like VX's Game_Map#setup replacing @map.
    const MapData *map(int id);
    // True while a successfully loaded map is held in the cache.
    bool isMapCached(int id) const {
        auto it = mapLoaded_.find(id);
        return it != mapLoaded_.end() && it->second;
    }
    void releaseMapsExcept(int keepId);
    std::string mapFileName(int id) const;

private:
    template <typename T>
    static const T *at(const std::vector<T> &v, int id) {
        return (id >= 0 && id < static_cast<int>(v.size())) ? &v[id] : nullptr;
    }
    std::string dir_;
    std::map<int, MapData> maps_;
    std::map<int, bool> mapLoaded_;
};

} // namespace rpg
