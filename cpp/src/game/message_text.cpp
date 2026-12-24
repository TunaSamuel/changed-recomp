#include "game/message_text.h"

#include <utility>

namespace game {
namespace {

// GNU Unifont at 16 px: wide glyphs are 16 px and all others are 8 px.
bool isWideGlyph(int cp) {
    return (cp >= 0x1100 && cp <= 0x115F) || cp == 0x2329 || cp == 0x232A ||
           (cp >= 0x2E80 && cp <= 0xA4CF && cp != 0x303F) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE30 && cp <= 0xFE6F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x20000 && cp <= 0x3FFFD);
}

struct Glyph {
    std::string bytes;
    int width = 0;
};

std::vector<Glyph> splitGlyphs(const std::string &text,
                               const std::function<int(const std::string &)> &measure) {
    std::vector<Glyph> glyphs;
    for (size_t i = 0; i < text.size();) {
        size_t start = i;
        unsigned char c = static_cast<unsigned char>(text[i]);
        int cp = c, extra = 0;
        if (c >= 0xF0) { cp = c & 0x07; extra = 3; }
        else if (c >= 0xE0) { cp = c & 0x0F; extra = 2; }
        else if (c >= 0xC0) { cp = c & 0x1F; extra = 1; }
        ++i;
        for (int k = 0; k < extra && i < text.size(); ++k, ++i)
            cp = (cp << 6) | (static_cast<unsigned char>(text[i]) & 0x3F);
        Glyph g;
        g.bytes = text.substr(start, i - start);
        if (measure) g.width = measure(g.bytes);
        if (g.width <= 0) g.width = isWideGlyph(cp) ? 16 : 8;
        glyphs.push_back(std::move(g));
    }
    return glyphs;
}

std::string joinGlyphs(const std::vector<Glyph> &take, size_t count) {
    std::string s;
    for (size_t i = 0; i < count; ++i) s += take[i].bytes;
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

int totalWidth(const std::vector<Glyph> &take) {
    int w = 0;
    for (const Glyph &g : take) w += g.width;
    return w;
}

std::vector<std::string> wrapOneLine(const std::string &line, int maxWidth,
                                     const std::function<int(const std::string &)> &measure) {
    std::vector<std::string> out;
    if (line.empty() || maxWidth <= 0) {
        out.push_back(line);
        return out;
    }
    std::vector<Glyph> glyphs = splitGlyphs(line, measure);
    std::vector<Glyph> cur;
    int curWidth = 0, lastSpace = -1;
    bool wrapped = false;
    for (const Glyph &g : glyphs) {
        bool space = g.bytes == " ";
        if (cur.empty() && space && wrapped) continue;
        if (!cur.empty() && curWidth + g.width > maxWidth) {
            if (space) {
                out.push_back(joinGlyphs(cur, cur.size()));
                cur.clear();
                curWidth = 0;
                lastSpace = -1;
                wrapped = true;
                continue;
            }
            if (lastSpace > 0 && lastSpace + 1 < static_cast<int>(cur.size())) {
                // Move the unfinished word after the last space to the next line.
                std::vector<Glyph> tail(cur.begin() + lastSpace + 1, cur.end());
                out.push_back(joinGlyphs(cur, static_cast<size_t>(lastSpace)));
                cur = std::move(tail);
                curWidth = totalWidth(cur);
                lastSpace = -1;
                wrapped = true;
                if (curWidth + g.width > maxWidth) {
                    out.push_back(joinGlyphs(cur, cur.size()));
                    cur.clear();
                    curWidth = 0;
                }
            } else {
                out.push_back(joinGlyphs(cur, cur.size()));
                cur.clear();
                curWidth = 0;
                lastSpace = -1;
                wrapped = true;
            }
        }
        if (space) lastSpace = static_cast<int>(cur.size());
        cur.push_back(g);
        curWidth += g.width;
    }
    if (!cur.empty()) out.push_back(joinGlyphs(cur, cur.size()));
    else if (out.empty()) out.push_back("");
    return out;
}

} // namespace

std::vector<MessageLine> wrapMessageText(const std::string &formatted, bool centerFromSource,
                                         int maxWidth,
                                         const std::function<int(const std::string &)> &measure) {
    std::vector<MessageLine> out;
    size_t start = 0;
    while (true) {
        size_t nl = formatted.find('\n', start);
        std::string hard =
            formatted.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (!hard.empty() && hard.back() == '\r') hard.pop_back();
        size_t spaces = hard.find_first_not_of(' ');
        if (spaces == std::string::npos) spaces = hard.size();
        bool center = spaces >= 2 || centerFromSource;
        if (spaces >= 2) hard = hard.substr(spaces);
        for (std::string &piece : wrapOneLine(hard, maxWidth, measure))
            out.push_back({std::move(piece), center});
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return out;
}

} // namespace game
