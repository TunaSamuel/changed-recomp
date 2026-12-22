#include "dump.h"

#include <cstdio>
#include <fstream>
#include <iostream>

#include "rpg/rpg.h"

namespace tools {
namespace {

std::string quote(const std::string &s) {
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

void writeAudio(std::ostream &out, const rpg::AudioRef &audio) {
    out << "{\"name\":" << quote(audio.name) << ",\"volume\":" << audio.volume
        << ",\"pitch\":" << audio.pitch << '}';
}

void writeParameters(std::ostream &out, const std::vector<VPtr> &parameters) {
    out << '[';
    for (size_t i = 0; i < parameters.size(); ++i) {
        if (i) out << ',';
        out << toJson(parameters[i], 0);
    }
    out << ']';
}

void writeMoveRoute(std::ostream &out, const rpg::MoveRoute &route) {
    out << "{\"repeat\":" << (route.repeat ? "true" : "false")
        << ",\"skippable\":" << (route.skippable ? "true" : "false")
        << ",\"wait\":" << (route.wait ? "true" : "false") << ",\"list\":[";
    for (size_t i = 0; i < route.list.size(); ++i) {
        if (i) out << ',';
        const rpg::MoveCommand &move = route.list[i];
        out << "{\"code\":" << move.code << ",\"parameters\":";
        writeParameters(out, move.parameters);
        out << '}';
    }
    out << "]}";
}

void writeCondition(std::ostream &out, const rpg::PageCondition &c) {
    out << "{\"switch1_valid\":" << (c.switch1Valid ? "true" : "false")
        << ",\"switch1_id\":" << c.switch1Id
        << ",\"switch2_valid\":" << (c.switch2Valid ? "true" : "false")
        << ",\"switch2_id\":" << c.switch2Id
        << ",\"variable_valid\":" << (c.variableValid ? "true" : "false")
        << ",\"variable_id\":" << c.variableId
        << ",\"variable_value\":" << c.variableValue
        << ",\"self_switch_valid\":" << (c.selfSwitchValid ? "true" : "false")
        << ",\"self_switch_ch\":" << quote(std::string(1, c.selfSwitchCh)) << '}';
}

void writePage(std::ostream &out, const rpg::EventPage &p) {
    out << "{\"trigger\":" << p.trigger << ",\"priority\":" << p.priorityType
        << ",\"through\":" << (p.through ? "true" : "false")
        << ",\"direction\":" << p.direction << ",\"pattern\":" << p.pattern
        << ",\"character_name\":" << quote(p.characterName)
        << ",\"character_index\":" << p.characterIndex
        << ",\"tile_id\":" << p.tileId
        << ",\"move_type\":" << p.moveType << ",\"move_speed\":" << p.moveSpeed
        << ",\"move_frequency\":" << p.moveFrequency
        << ",\"walk_anime\":" << (p.walkAnime ? "true" : "false")
        << ",\"step_anime\":" << (p.stepAnime ? "true" : "false")
        << ",\"direction_fix\":" << (p.directionFix ? "true" : "false")
        << ",\"condition\":";
    writeCondition(out, p.condition);
    out << ",\"move_route\":";
    writeMoveRoute(out, p.moveRoute);
    out << ",\"commands\":[";
    for (size_t i = 0; i < p.list.size(); ++i) {
        if (i) out << ',';
        const rpg::EventCommand &c = p.list[i];
        out << "{\"code\":" << c.code << ",\"indent\":" << c.indent << ",\"parameters\":";
        writeParameters(out, c.parameters);
        out << '}';
    }
    out << "]}";
}

void writeEvent(std::ostream &out, const rpg::EventData &event) {
    out << "{\"id\":" << event.id << ",\"name\":" << quote(event.name)
        << ",\"x\":" << event.x << ",\"y\":" << event.y << ",\"pages\":[";
    for (size_t i = 0; i < event.pages.size(); ++i) {
        if (i) out << ',';
        writePage(out, event.pages[i]);
    }
    out << "]}";
}

void writeMap(std::ostream &out, rpg::Database &db, int id) {
    const rpg::MapData *m = db.map(id);
    const auto info = db.mapInfos.find(id);
    std::string name = info != db.mapInfos.end() ? info->second.name : "";
    out << "{\"id\":" << id << ",\"name\":" << quote(name);
    if (!m) {
        out << ",\"missing\":true}";
        return;
    }
    out << ",\"display_name\":" << quote(m->displayName)
        << ",\"width\":" << m->width << ",\"height\":" << m->height
        << ",\"scroll_type\":" << m->scrollType
        << ",\"encounter_step\":" << m->encounterStep << ",\"bgm\":";
    writeAudio(out, m->bgm);
    out << ",\"bgs\":";
    writeAudio(out, m->bgs);
    out << ",\"autoplay_bgm\":" << (m->autoplayBgm ? "true" : "false")
        << ",\"autoplay_bgs\":" << (m->autoplayBgs ? "true" : "false")
        << ",\"parallax_name\":" << quote(m->parallaxName)
        << ",\"parallax_show\":" << (m->parallaxShow ? "true" : "false")
        << ",\"parallax_loop_x\":" << (m->parallaxLoopX ? "true" : "false")
        << ",\"parallax_loop_y\":" << (m->parallaxLoopY ? "true" : "false")
        << ",\"parallax_sx\":" << m->parallaxSx << ",\"parallax_sy\":" << m->parallaxSy;

    out << ",\"tiles\":{\"layers\":[";
    for (int z = 0; z < 3; ++z) {
        if (z) out << ',';
        out << '[';
        for (int y = 0; y < m->height; ++y) {
            if (y) out << ',';
            out << '[';
            for (int x = 0; x < m->width; ++x) {
                if (x) out << ',';
                out << m->data.get(x, y, z);
            }
            out << ']';
        }
        out << ']';
    }
    out << "]}";

    out << ",\"events\":[";
    bool first = true;
    for (const auto &kv : m->events) {
        if (!first) out << ',';
        first = false;
        writeEvent(out, kv.second);
    }
    out << "]}";
}

} // namespace

bool dumpDatabase(rpg::Database &db, const std::string &path, std::string &error) {
    std::ofstream file;
    std::ostream *out = &std::cout;
    if (path != "-") {
        file.open(path, std::ios::binary | std::ios::trunc);
        if (!file) {
            error = "cannot write " + path;
            return false;
        }
        out = &file;
    }

    *out << "{\"game\":" << quote(db.system.gameTitle)
         << ",\"start\":{\"map\":" << db.system.startMapId << ",\"x\":" << db.system.startX
         << ",\"y\":" << db.system.startY << "},\"system\":{\"title_bgm\":";
    writeAudio(*out, db.system.titleBgm);
    *out << "},\"maps\":[";

    bool first = true;
    for (const auto &kv : db.mapInfos) {
        if (!first) *out << ',';
        first = false;
        writeMap(*out, db, kv.first);
        db.releaseMapsExcept(0);
    }
    *out << "],\"common_events\":[";
    for (size_t i = 1; i < db.commonEvents.size(); ++i) {
        if (i > 1) *out << ',';
        const rpg::CommonEvent &ce = db.commonEvents[i];
        *out << "{\"id\":" << ce.id << ",\"name\":" << quote(ce.name)
             << ",\"trigger\":" << ce.trigger << ",\"switch_id\":" << ce.switchId
             << ",\"commands\":[";
        for (size_t k = 0; k < ce.list.size(); ++k) {
            if (k) *out << ',';
            const rpg::EventCommand &c = ce.list[k];
            *out << "{\"code\":" << c.code << ",\"indent\":" << c.indent << ",\"parameters\":";
            writeParameters(*out, c.parameters);
            *out << '}';
        }
        *out << "]}";
    }
    *out << "]}\n";
    if (!*out) {
        error = "write failed";
        return false;
    }
    return true;
}

} // namespace tools
