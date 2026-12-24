#include "render.h"

#include "game/message_text.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#pragma GCC diagnostic pop

namespace render {
namespace {

const int kTile = 32;

// VX autotile quarter tiles, indexed by the 48 shapes of a tile id.
const int kAutotileParts[48][4] = {
    {18, 17, 14, 13}, {2, 14, 17, 18}, {13, 3, 17, 18}, {2, 3, 17, 18},
    {13, 14, 17, 7},  {2, 14, 17, 7},  {13, 3, 17, 7},  {2, 3, 17, 7},
    {13, 14, 6, 18},  {2, 14, 6, 18},  {13, 3, 6, 18},  {2, 3, 6, 18},
    {13, 14, 6, 7},   {2, 14, 6, 7},   {13, 3, 6, 7},   {2, 3, 6, 7},
    {16, 17, 12, 13}, {16, 3, 12, 13}, {16, 17, 12, 7}, {12, 3, 16, 7},
    {10, 9, 14, 13},  {10, 9, 14, 7},  {10, 9, 6, 13},  {10, 9, 6, 7},
    {18, 19, 14, 15}, {18, 19, 6, 15}, {2, 19, 14, 15}, {2, 19, 6, 15},
    {18, 17, 22, 21}, {2, 17, 22, 21}, {18, 3, 22, 21}, {2, 3, 21, 22},
    {16, 19, 12, 15}, {10, 9, 22, 21}, {8, 9, 12, 13},  {8, 9, 12, 7},
    {10, 11, 14, 15}, {10, 11, 6, 15}, {18, 19, 22, 23}, {2, 19, 22, 23},
    {16, 17, 20, 21}, {16, 3, 20, 21}, {8, 11, 12, 15}, {8, 9, 20, 21},
    {16, 19, 20, 23}, {10, 11, 22, 23}, {8, 11, 20, 23}, {0, 1, 4, 5}};

// A3 and wall parts of A1/A4 use 16 shapes (no inner corners).
const int kWallParts[16][4] = {
    {10, 9, 6, 5}, {8, 9, 4, 5}, {2, 1, 6, 5}, {0, 1, 4, 5},
    {10, 11, 6, 7}, {8, 11, 4, 7}, {2, 3, 6, 7}, {0, 3, 4, 7},
    {10, 9, 14, 13}, {8, 9, 12, 13}, {2, 1, 14, 13}, {0, 1, 12, 13},
    {10, 11, 14, 15}, {10, 11, 6, 7}, {2, 3, 14, 15}, {0, 3, 12, 15}};

// Waterfall shapes in A1: two tiles wide, animated down the sheet.
const int kWaterfallParts[3][4] = {{2, 1, 5, 6}, {0, 1, 4, 5}, {2, 3, 6, 7}};

bool isWallA1(int autotile) { return autotile % 2 == 1 && autotile >= 5 && autotile <= 15; }

bool isWallA4(int id) {
    return (id >= 6272 && id <= 6655) || (id >= 7040 && id <= 7423) || id > 7807;
}

struct A1Layout {
    int sx, sy;   // base position inside TileA1
    int frames;   // 3 = animated
};

// A1 is 512x384 with 16 kinds laid out in two 64-pixel columns of water and
// static blocks. Water kinds are three frames side by side; waterfalls are
// three frames stacked.
A1Layout a1Layout(int kind, int frame) {
    A1Layout out{0, 0, 0};
    switch (kind) {
    case 0: out = {0, 0, 3}; break;
    case 1: out = {0, 96, 3}; break;
    case 2: out = {192, 0, 1}; break;
    case 3: out = {192, 96, 1}; break;
    case 4: out = {256, 0, 3}; break;
    case 5: out = {448, frame * 32, 1}; break;
    case 6: out = {256, 96, 3}; break;
    case 7: out = {448, 96 + frame * 32, 1}; break;
    case 8: out = {0, 192, 3}; break;
    case 9: out = {192, 192 + frame * 32, 1}; break;
    case 10: out = {0, 288, 3}; break;
    case 11: out = {192, 288 + frame * 32, 1}; break;
    case 12: out = {256, 192, 3}; break;
    case 13: out = {448, 192 + frame * 32, 1}; break;
    case 14: out = {256, 288, 3}; break;
    case 15: out = {448, 288 + frame * 32, 1}; break;
    default: out = {0, 0, 1}; break;
    }
    if (out.frames == 3) out.sx += std::min(frame, 2) * 64;
    return out;
}

int nextCodepoint(const std::string &s, size_t &i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
        ++i;
        return c;
    }
    int cp = 0, extra = 0;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
    else { ++i; return '?'; }
    ++i;
    for (int k = 0; k < extra && i < s.size(); ++k) {
        cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
        ++i;
    }
    return cp;
}

int codepointCount(const std::string &s) {
    int n = 0;
    size_t i = 0;
    while (i < s.size()) {
        nextCodepoint(s, i);
        ++n;
    }
    return n;
}

bool validFontData(const std::vector<unsigned char> &data) {
    auto u16 = [&](size_t off) {
        return (static_cast<unsigned>(data[off]) << 8) | data[off + 1];
    };
    auto u32 = [&](size_t off) {
        return (static_cast<unsigned>(data[off]) << 24) |
               (static_cast<unsigned>(data[off + 1]) << 16) |
               (static_cast<unsigned>(data[off + 2]) << 8) | data[off + 3];
    };
    const size_t size = data.size();
    if (size < 12) return false;
    size_t base = 0;
    if (u32(0) == 0x74746366u) {   // ttcf collection
        if (size < 16) return false;
        const unsigned numFonts = u32(8);
        if (numFonts == 0 || size < 12 + static_cast<size_t>(numFonts) * 4) return false;
        base = u32(12);
    }
    if (base > size || size - base < 12) return false;
    const unsigned flavor = u32(base);
    if (flavor != 0x00010000u && flavor != 0x4f54544fu && flavor != 0x74727565u)
        return false;
    const unsigned numTables = u16(base + 4);
    if (numTables == 0 || numTables > 512) return false;
    const size_t dirEnd = base + 12 + static_cast<size_t>(numTables) * 16;
    if (dirEnd > size) return false;
    for (unsigned i = 0; i < numTables; ++i) {
        const size_t rec = base + 12 + static_cast<size_t>(i) * 16;
        const unsigned tableOffset = u32(rec + 8);
        const unsigned tableLength = u32(rec + 12);
        if (tableOffset > size || tableLength > size - tableOffset) return false;
    }
    return true;
}

bool readFontFile(const std::string &path, std::vector<unsigned char> &data) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    file.seekg(0, std::ios::end);
    std::streamoff size = file.tellg();
    if (size <= 0) return false;
    file.seekg(0, std::ios::beg);
    data.resize(static_cast<size_t>(size));
    if (!file.read(reinterpret_cast<char *>(data.data()), size)) {
        data.clear();
        return false;
    }
    return true;
}

} // namespace

Renderer::~Renderer() { shutdown(); }

std::string Renderer::findFont(const std::string &gameDir) {
    // The game's font is part of the player's copy. Unifont sits next to the
    // data files; a Fonts/ folder is accepted too.
    const std::string candidates[] = {
        gameDir + "/Unifont.ttf", gameDir + "/Fonts/Unifont.ttf",
        gameDir + "/Graphics/Fonts/Unifont.ttf", gameDir + "/Graphics/System/Unifont.ttf"};
    for (const std::string &path : candidates) {
        std::vector<unsigned char> data;
        if (!readFontFile(path, data) || !validFontData(data)) continue;
        stbtt_fontinfo info;
        if (stbtt_InitFont(&info, data.data(), stbtt_GetFontOffsetForIndex(data.data(), 0)))
            return path;
    }
    return std::string();
}

void Renderer::init(SDL_Renderer *sdl, asset::Loader *assets, const std::string &gameDir) {
    shutdown();
    sdl_ = sdl;
    assets_ = assets;

    const std::string fontPath = findFont(gameDir);
    if (fontPath.empty() || !readFontFile(fontPath, fontData_)) return;
    auto *info = new stbtt_fontinfo();
    if (stbtt_InitFont(info, fontData_.data(), stbtt_GetFontOffsetForIndex(fontData_.data(), 0))) {
        fontInfo_ = info;
        fontScale_ = stbtt_ScaleForPixelHeight(info, 16.0f);
        int ascent = 0, descent = 0, lineGap = 0;
        stbtt_GetFontVMetrics(info, &ascent, &descent, &lineGap);
        ascent_ = ascent * fontScale_;
        smallScale_ = stbtt_ScaleForPixelHeight(info, 12.0f);
        smallAscent_ = ascent * smallScale_;
        smallReady_ = true;
        fontReady_ = true;
    } else {
        delete info;
        fontData_.clear();
    }
}

void Renderer::shutdown() {
    for (auto &kv : textures_)
        if (kv.second) SDL_DestroyTexture(kv.second);
    textures_.clear();
    for (auto &kv : fileImages_)
        if (kv.second.texture) SDL_DestroyTexture(kv.second.texture);
    fileImages_.clear();
    fileImageUses_ = 0;
    ++fileImageGeneration_;
    missing_.clear();
    textureBytes_.clear();
    textureUsed_.clear();
    textureFrame_.clear();
    textureTick_ = 0;
    frameSerial_ = 0;
    dynamicBytes_ = 0;
    textureBytesTotal_ = 0;
    textureLoads_ = 0;
    textureEvictions_ = 0;
    for (auto &kv : glyphs_) {
        if (kv.second.texture) SDL_DestroyTexture(kv.second.texture);
    }
    glyphs_.clear();
    for (auto &kv : smallGlyphs_) {
        if (kv.second.texture) SDL_DestroyTexture(kv.second.texture);
    }
    smallGlyphs_.clear();
    advanceCache_.clear();
    smallReady_ = false;
    bigReady_ = false;
    if (fontInfo_) {
        delete static_cast<stbtt_fontinfo *>(fontInfo_);
        fontInfo_ = nullptr;
    }
    fontData_.clear();
    fontReady_ = false;
    for (SDL_Texture *&sheet : sheets_) sheet = nullptr;
    sheetsReady_ = false;
    skin_ = nullptr;
    skinReady_ = false;
    sdl_ = nullptr;
}

SDL_Texture *Renderer::texture(const std::string &folder, const std::string &name) {
    if (!sdl_ || !assets_ || name.empty()) return nullptr;
    std::string key = folder + "/" + name;
    auto it = textures_.find(key);
    if (it != textures_.end()) {
        textureUsed_[key] = ++textureTick_;
        textureFrame_[key] = frameSerial_;
        return it->second;
    }
    if (missing_.count(key)) return nullptr;
    const asset::Image *image = assets_->image(folder, name);
    if (!image || !image->valid()) {
        missing_[key] = true;
        return nullptr;
    }
    SDL_Texture *tex = SDL_CreateTexture(sdl_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC,
                                         image->width, image->height);
    if (!tex) {
        missing_[key] = true;
        return nullptr;
    }
    SDL_UpdateTexture(tex, nullptr, image->rgba.data(), image->width * 4);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    // The texture has its own copy; free the decoded pixels at once.
    assets_->forgetImage(folder, name);
    textures_[key] = tex;
    ++textureLoads_;
    rememberTexture(folder, name, tex);
    return tex;
}

void Renderer::rememberTexture(const std::string &folder, const std::string &name,
                               SDL_Texture *tex) {
    std::string key = folder + "/" + name;
    int w = 0, h = 0;
    SDL_QueryTexture(tex, nullptr, nullptr, &w, &h);
    size_t bytes = static_cast<size_t>(std::max(0, w)) * static_cast<size_t>(std::max(0, h)) * 4;
    textureBytes_[key] = bytes;
    textureBytesTotal_ += bytes;
    textureUsed_[key] = ++textureTick_;
    textureFrame_[key] = frameSerial_;
    if (folder == "Characters" || folder == "Pictures" || folder == "Animations" ||
        folder == "Parallaxes") {
        dynamicBytes_ += bytes;
        trimTextures(key);
    }
}

void Renderer::trimTextures(const std::string &keep) {
    // Drop the least recently used character or picture texture until the
    // budget is met. The caller's texture stays so the returned pointer is
    // always valid, even when that one texture is larger than the budget.
    auto dynamic = [](const std::string &key) {
        return key.rfind("Characters/", 0) == 0 || key.rfind("Pictures/", 0) == 0 ||
               key.rfind("Animations/", 0) == 0 || key.rfind("Parallaxes/", 0) == 0;
    };
    while (dynamicBytes_ > kDynamicBytesLimit) {
        std::string victim;
        unsigned long long oldest = 0;
        for (const auto &kv : textureUsed_) {
            if (kv.first == keep || !dynamic(kv.first)) continue;
            if (textures_.find(kv.first) == textures_.end()) continue;
            // Keep sheets that recent frames drew. If a room needs more than
            // the budget, evicting one of its sheets would only decode and
            // upload it again on the next frame.
            auto last = textureFrame_.find(kv.first);
            if (last != textureFrame_.end() && frameSerial_ <= last->second + kHotFrames) continue;
            if (victim.empty() || kv.second < oldest) {
                victim = kv.first;
                oldest = kv.second;
            }
        }
        if (victim.empty()) break;
        SDL_DestroyTexture(textures_[victim]);
        textures_.erase(victim);
        dynamicBytes_ -= textureBytes_[victim];
        textureBytesTotal_ -= textureBytes_[victim];
        ++textureEvictions_;
        textureBytes_.erase(victim);
        textureUsed_.erase(victim);
        textureFrame_.erase(victim);
    }
}

void Renderer::beginFrame() {
    // One rendered frame of texture use, for every screen (title, map, save).
    // Sheets this frame does not draw age, and anything above the budget is
    // dropped once it is no longer hot: a room that needs more than the
    // budget keeps all its sheets (no per-frame decode), and sheets left over
    // from an earlier room are freed about kHotFrames later even when no new
    // texture is loaded.
    ++frameSerial_;
    if (dynamicBytes_ > kDynamicBytesLimit) trimTextures(std::string());
}

int Renderer::spriteFrameHeight(const std::string &name, int tileId) {
    if (tileId > 0 || name.empty()) return kTile;
    SDL_Texture *tex = texture("Characters", name);
    if (!tex) return kTile;
    int tw = 0, th = 0;
    SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
    bool single = name[0] == '$' || (name.size() > 1 && name[0] == '!' && name[1] == '$');
    int ch = single ? th / 4 : th / 8;
    return ch > 0 ? ch : kTile;
}

void Renderer::ensureSheets() {
    if (sheetsReady_) return;
    sheetsReady_ = true;
    static const char *const names[9] = {"TileA1", "TileA2", "TileA3", "TileA4", "TileA5",
                                          "TileB",  "TileC",  "TileD",  "TileE"};
    for (int i = 0; i < 9; ++i) sheets_[i] = texture("System", names[i]);
}

void Renderer::drawQuadrant(SDL_Texture *sheet, int srcX, int srcY, int dx, int dy) {
    SDL_Rect src{srcX, srcY, 16, 16};
    SDL_Rect dst{dx, dy, 16, 16};
    SDL_RenderCopy(sdl_, sheet, &src, &dst);
}

void Renderer::drawTileId(int id, int dx, int dy, int frame) {
    if (id <= 0) return;
    if (id < 1024) {   // TileB, C, D, E
        int set = id / 256;
        SDL_Texture *sheet = sheets_[5 + set];
        if (!sheet) return;
        int sub = id % 256;
        int sx, sy;
        if (sub < 128) {
            sx = (sub % 8) * kTile;
            sy = (sub / 8) * kTile;
        } else {
            sub -= 128;
            sx = (sub % 8) * kTile + 256;
            sy = (sub / 8) * kTile;
        }
        SDL_Rect src{sx, sy, kTile, kTile};
        SDL_Rect dst{dx, dy, kTile, kTile};
        SDL_RenderCopy(sdl_, sheet, &src, &dst);
        return;
    }
    if (id < 1664) {   // TileA5: plain 8x16 tiles
        SDL_Texture *sheet = sheets_[4];
        if (!sheet) return;
        int sub = id - 1536;
        SDL_Rect src{(sub % 8) * kTile, (sub / 8) * kTile, kTile, kTile};
        SDL_Rect dst{dx, dy, kTile, kTile};
        SDL_RenderCopy(sdl_, sheet, &src, &dst);
        return;
    }
    if (id < 2816) {   // TileA1: animated water and waterfalls
        SDL_Texture *sheet = sheets_[0];
        if (!sheet) return;
        int sub = id - 2048;
        int autotile = sub / 48;
        int autoId = sub % 48;
        int kind = std::max(0, std::min(autotile, 15));
        A1Layout layout = a1Layout(kind, frame);
        const int *parts;
        if (isWallA1(kind)) {
            parts = kWaterfallParts[std::min(autoId % 4, 2)];
        } else {
            parts = kAutotileParts[autoId];
        }
        for (int i = 0; i < 4; ++i) {
            int px = (parts[i] % 4) * 16 + layout.sx;
            int py = (parts[i] / 4) * 16 + layout.sy;
            drawQuadrant(sheet, px, py, dx + (i % 2) * 16, dy + (i / 2) * 16);
        }
        return;
    }
    if (id < 4352) {   // TileA2: ground autotiles, 8x4 blocks
        SDL_Texture *sheet = sheets_[1];
        if (!sheet) return;
        int sub = id - 2816;
        int autotile = sub / 48;
        int autoId = sub % 48;
        int sx = (autotile % 8) * 64;
        int sy = (autotile / 8) * 96;
        const int *parts = kAutotileParts[autoId];
        for (int i = 0; i < 4; ++i) {
            drawQuadrant(sheet, (parts[i] % 4) * 16 + sx, (parts[i] / 4) * 16 + sy,
                         dx + (i % 2) * 16, dy + (i / 2) * 16);
        }
        return;
    }
    if (id < 5888) {   // TileA3: building autotiles, 8x4 wall blocks
        SDL_Texture *sheet = sheets_[2];
        if (!sheet) return;
        int sub = id - 4352;
        int autotile = sub / 48;
        int autoId = sub % 48;
        if (autoId >= 16) return;
        int sx = (autotile % 8) * 64;
        int sy = (autotile / 8) * 64;
        const int *parts = kWallParts[autoId];
        for (int i = 0; i < 4; ++i) {
            drawQuadrant(sheet, (parts[i] % 4) * 16 + sx, (parts[i] / 4) * 16 + sy,
                         dx + (i % 2) * 16, dy + (i / 2) * 16);
        }
        return;
    }
    if (id < 8192) {   // TileA4: walls and ceilings
        SDL_Texture *sheet = sheets_[3];
        if (!sheet) return;
        int sub = id - 5888;
        int autotile = sub / 48;
        int autoId = sub % 48;
        static const int rowY[6] = {0, 96, 160, 256, 320, 416};
        int sx = (autotile % 8) * 64;
        int sy = rowY[std::max(0, std::min(autotile / 8, 5))];
        const int *parts;
        if (isWallA4(id)) {
            if (autoId >= 16) return;
            parts = kWallParts[autoId];
        } else {
            parts = kAutotileParts[autoId];
        }
        for (int i = 0; i < 4; ++i) {
            drawQuadrant(sheet, (parts[i] % 4) * 16 + sx, (parts[i] / 4) * 16 + sy,
                         dx + (i % 2) * 16, dy + (i / 2) * 16);
        }
        return;
    }
}

void Renderer::drawCharacter(const std::string &name, int index, int dir, int pattern,
                             int cx, int bottom, int opacity, int blend, bool tileOffset) {
    if (name.empty()) return;
    SDL_Texture *tex = texture("Characters", name);
    if (!tex) return;
    int tw = 0, th = 0;
    SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
    bool single = name[0] == '$' || (name.size() > 1 && name[0] == '!' && name[1] == '$');
    bool noOffset = name[0] == '!';
    int cw, ch;
    if (single) {
        cw = tw / 3;
        ch = th / 4;
    } else {
        cw = tw / 12;
        ch = th / 8;
    }
    if (cw <= 0 || ch <= 0) return;
    index = std::max(0, std::min(index, single ? 0 : 7));
    int pat = (pattern >= 0 && pattern < 3) ? pattern : 1;
    int d = (dir >= 2) ? (dir - 2) / 2 : 0;
    int sx = single ? pat * cw : ((index % 4) * 3 + pat) * cw;
    int sy = single ? d * ch : ((index / 4) * 4 + d) * ch;
    SDL_Rect src{sx, sy, cw, ch};
    SDL_Rect dst{cx - cw / 2, bottom - ch - ((noOffset || !tileOffset) ? 0 : 4), cw, ch};
    SDL_BlendMode saved = SDL_BLENDMODE_BLEND;
    SDL_GetTextureBlendMode(tex, &saved);
    if (opacity < 255)
        SDL_SetTextureAlphaMod(tex, static_cast<Uint8>(std::max(0, std::min(opacity, 255))));
    if (blend == 1) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_ADD);
    SDL_RenderCopy(sdl_, tex, &src, &dst);
    SDL_SetTextureBlendMode(tex, saved);
    if (opacity < 255) SDL_SetTextureAlphaMod(tex, 255);
}

static int jumpArcOf(const game::MoveState &mv) {
    if (mv.jumpCount <= 0) return 0;
    int n = mv.jumpCount >= mv.jumpPeak ? mv.jumpCount - mv.jumpPeak
                                        : mv.jumpPeak - mv.jumpCount;
    return (mv.jumpPeak * mv.jumpPeak - n * n) / 2;
}

static int floorDivOf(int a, int b) {
    int q = a / b;
    if (a % b != 0 && ((a < 0) != (b < 0))) --q;
    return q;
}

// Game_Map#adjust_x / adjust_y, then Game_Character#screen_x / screen_y.
// Ruby integer division rounds down. The +8007 and -1000 terms make the
// coordinate floor((adjust + 7) / 8) + 16 (x) or + 32 (y).
static int adjustXOf(const game::Game &g, int realX) {
    if (!g.map) return realX - g.displayX;
    bool loop = g.map->scrollType == 2 || g.map->scrollType == 3;
    int margin = (g.map->width - 17) * 256 / 2;
    if (loop && realX < g.displayX - margin)
        return realX - g.displayX + g.map->width * 256;
    return realX - g.displayX;
}

static int adjustYOf(const game::Game &g, int realY) {
    if (!g.map) return realY - g.displayY;
    bool loop = g.map->scrollType == 1 || g.map->scrollType == 3;
    int margin = (g.map->height - 13) * 256 / 2;
    if (loop && realY < g.displayY - margin)
        return realY - g.displayY + g.map->height * 256;
    return realY - g.displayY;
}

static int characterScreenX(const game::Game &g, int realX) {
    return floorDivOf(adjustXOf(g, realX) + 8007, 8) - 1000 + 16;
}

static int characterScreenY(const game::Game &g, int realY) {
    return floorDivOf(adjustYOf(g, realY) + 8007, 8) - 1000 + 32;
}

void Renderer::updateCharacterEase(game::Game &g) {
    if (easeGeneration_ != g.spritesetGeneration) {
        ease_.clear();
        easeGeneration_ = g.spritesetGeneration;
        easeFrame_ = -1;
    }
    if (easeFrame_ == g.frameCount) return;
    easeFrame_ = g.frameCount;
    // $gg86_ease = ($speedRatioActual < 0), sampled before updateSpeedControl.
    if (!g.spriteEaseActive) {
        ease_.clear();
        return;
    }
    auto target = [&](const game::MoveState &mv, bool tile, const std::string &name,
                      int &tx, int &ty) {
        tx = characterScreenX(g, mv.realX);
        int baseY = characterScreenY(g, mv.realY) - jumpArcOf(mv);
        bool object = tile || (!name.empty() && name[0] == '!');
        ty = baseY - (object ? 0 : 4);
    };
    auto step = [&](int key, int tx, int ty) {
        EaseState &st = ease_[key];
        if (!st.has || std::abs(tx - st.px) > 32 || std::abs(ty - st.py) > 32) {
            st.px = tx;
            st.py = ty;
            st.has = true;
            return;
        }
        st.px = static_cast<int>(std::lround(st.px + (tx - st.px) * 0.5));
        st.py = static_cast<int>(std::lround(st.py + (ty - st.py) * 0.5));
    };
    for (const game::RuntimeEvent &ev : g.events) {
        if (!ev.data || ev.data->id <= 0) continue;
        std::string name = ev.mv.hasGraphic ? ev.mv.graphicName
                                            : (ev.page ? ev.page->characterName : std::string());
        bool tile = ev.tileId > 0 || (ev.page && ev.page->tileId > 0);
        int tx, ty;
        target(ev.mv, tile, name, tx, ty);
        step(ev.data->id, tx, ty);
    }
    std::string pname;
    if (g.playerMv.hasGraphic) {
        pname = g.playerMv.graphicName;
    } else if (const rpg::Actor *actor = g.db.actor(g.party.empty() ? 1 : g.party[0])) {
        pname = actor->characterName;
    }
    int tx, ty;
    target(g.playerMv, false, pname, tx, ty);
    step(0, tx, ty);
}

void Renderer::easedPosition(game::Game &g, int key, int targetX, int targetY,
                             int &x, int &y) const {
    x = targetX;
    y = targetY;
    if (!g.spriteEaseActive) return;
    auto it = ease_.find(key);
    if (it != ease_.end() && it->second.has) {
        x = it->second.px;
        y = it->second.py;
    }
}

void Renderer::drawMap(game::Game &g) {
    if (!sdl_ || !g.map) return;
    ensureSheets();
    const rpg::MapData &map = *g.map;
    const int viewW = 544, viewH = 416;
    // Game_Map#display_x/display_y hold the top-left of the view (1/256 tile
    // units). The player camera and Scroll Map (command 204) both move them.
    int camXBase = static_cast<int>(std::lround(g.displayX / 8.0));
    int camY = static_cast<int>(std::lround(g.displayY / 8.0));
    // VX shakes only the map viewport, and only left and right.
    int shakeX = static_cast<int>(std::lround(g.shake));
    int camX = camXBase + shakeX;
    // Timing v8.6: while slow motion is on, each character sprite eases
    // toward its target position once per rendered frame. Advance every
    // event (even off-screen) and the player before drawing this frame.
    updateCharacterEase(g);

    int frame = static_cast<int>((g.frameCount / 20) % 3);
    int x0 = std::max(0, camX / kTile - 1);
    int x1 = std::min(map.width - 1, (camX + viewW) / kTile + 1);
    int y0 = std::max(0, camY / kTile);
    int y1 = std::min(map.height - 1, (camY + viewH) / kTile);

    // The parallax plane sits at z = -100, behind every tile.
    drawParallax(g);

    // Lower pass: tiles that sit under characters.
    for (int z = 0; z < 3; ++z) {
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                int id = map.data.get(x, y, z);
                if (id <= 0) continue;
                if ((g.db.system.passageFlag(id) & 0x10) == 0x10) continue;
                drawTileId(id, x * kTile - camX, y * kTile - camY, frame);
            }
        }
    }

    // Sprite order follows VX Sprite_Character#screen_z:
    //   priority 2 -> 200, priority 0 -> 60,
    //   priority 1 tile with a star passage -> 160, other priority 1 tile -> 40,
    //   other characters and the player -> 100.
    // In one group the larger drawn y is in front; on a tie the character made
    // later is in front (events in map order, then the player). A puddle tile
    // event (priority 1, z 40) therefore always stays under the player.
    struct SpriteRef {
        const game::RuntimeEvent *ev = nullptr;
        bool player = false;
        int x = 0, y = 0, order = 0;
    };
    std::vector<SpriteRef> z40, z60, z100, z160, z200;
    // Skip events far outside the view before their sheet is decoded. The
    // top margin is large because a few events use very tall sprite sheets
    // whose bottom edge is on screen while their tile is above the view.
    auto onScreen = [&](int realX, int realY) {
        int sx = static_cast<int>(std::lround(realX / 8.0)) - camX;
        int sy = static_cast<int>(std::lround(realY / 8.0)) - camY;
        return sx > -160 && sx < viewW + 160 && sy > -270 && sy < viewH + 64;
    };
    int order = 0;
    for (const game::RuntimeEvent &ev : g.events) {
        ++order;
        if (ev.erased || !ev.page) continue;
        // Do not decode sheets for events far outside the view.
        if (!onScreen(ev.mv.realX, ev.mv.realY)) continue;
        SpriteRef ref{&ev, false, ev.mv.realX, ev.mv.realY, order};
        if (ev.priorityType >= 2) z200.push_back(ref);
        else if (ev.priorityType == 0) z60.push_back(ref);
        else if (ev.tileId > 0) {
            int flag = g.db.system.passageFlag(ev.tileId);
            if ((flag & 0x10) == 0x10) z160.push_back(ref);
            else z40.push_back(ref);
        } else {
            z100.push_back(ref);
        }
    }
    z100.push_back({nullptr, true, g.playerMv.realX, g.playerMv.realY, ++order});
    auto byY = [](const SpriteRef &a, const SpriteRef &b) {
        if (a.y != b.y) return a.y < b.y;
        return a.order < b.order;
    };
    for (std::vector<SpriteRef> *group : {&z40, &z60, &z100, &z160, &z200})
        std::sort(group->begin(), group->end(), byY);

    auto drawRef = [&](const SpriteRef &ref) {
        if (ref.player) {
            if (g.playerMv.transparent) return;
            std::string name;
            int index = 0;
            if (g.playerMv.hasGraphic) {
                name = g.playerMv.graphicName;
                index = g.playerMv.graphicIndex;
            } else {
                const rpg::Actor *actor = g.db.actor(g.party.empty() ? 1 : g.party[0]);
                if (actor) {
                    name = actor->characterName;
                    index = actor->characterIndex;
                }
            }
            if (name.empty()) return;
            bool object = name[0] == '!';
            int tx = characterScreenX(g, g.playerMv.realX);
            int baseY = characterScreenY(g, g.playerMv.realY) - jumpArcOf(g.playerMv);
            int ty = baseY - (object ? 0 : 4);
            int ex, ey;
            easedPosition(g, 0, tx, ty, ex, ey);
            int bottom = ey + (object ? 0 : 4);
            drawCharacter(name, index, g.playerDir, g.playerMv.pattern, ex - shakeX, bottom,
                          g.playerMv.opacity, g.playerMv.blendType);
            return;
        }
        const game::RuntimeEvent &ev = *ref.ev;
        if (ev.mv.transparent) return;
        int id = ev.data ? ev.data->id : 0;
        int tx = characterScreenX(g, ev.mv.realX);
        int baseY = characterScreenY(g, ev.mv.realY) - jumpArcOf(ev.mv);
        if (ev.page->tileId > 0) {
            int ex, ey;
            easedPosition(g, id, tx, baseY, ex, ey);
            drawTileId(ev.page->tileId, ex - kTile / 2 - shakeX, ey - kTile, frame);
            return;
        }
        std::string name = ev.mv.hasGraphic ? ev.mv.graphicName : ev.page->characterName;
        int index = ev.mv.hasGraphic ? ev.mv.graphicIndex : ev.page->characterIndex;
        if (name.empty()) return;
        bool object = name[0] == '!';
        int ty = baseY - (object ? 0 : 4);
        int ex, ey;
        easedPosition(g, id, tx, ty, ex, ey);
        int bottom = ey + (object ? 0 : 4);
        drawCharacter(name, index, ev.dir, ev.mv.pattern, ex - shakeX, bottom,
                      ev.mv.opacity, ev.mv.blendType);
    };

    for (const SpriteRef &ref : z40) drawRef(ref);
    for (const SpriteRef &ref : z60) drawRef(ref);
    for (const SpriteRef &ref : z100) drawRef(ref);
    for (const SpriteRef &ref : z160) drawRef(ref);

    // Upper pass: over-tiles (walls, roofs) are drawn above characters.
    for (int z = 0; z < 3; ++z) {
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                int id = map.data.get(x, y, z);
                if (id <= 0) continue;
                if ((g.db.system.passageFlag(id) & 0x10) != 0x10) continue;
                drawTileId(id, x * kTile - camX, y * kTile - camY, frame);
            }
        }
    }

    for (const SpriteRef &ref : z200) drawRef(ref);

    // Balloon icons float above the character's sprite: VX puts the balloon
    // bottom at screen_y - sprite height, so a taller custom sheet needs its
    // own frame height instead of a fixed 32 pixels.
    for (const game::RuntimeEvent &ev : g.events) {
        if (ev.erased || !ev.page || ev.balloonId <= 0) continue;
        if (!onScreen(ev.mv.realX, ev.mv.realY)) continue;
        int cx = characterScreenX(g, ev.mv.realX) - shakeX;
        int bottom = characterScreenY(g, ev.mv.realY) - jumpArcOf(ev.mv);
        std::string name = ev.mv.hasGraphic ? ev.mv.graphicName : ev.page->characterName;
        drawBalloon(ev.balloonId, ev.balloonTimer, cx, bottom, spriteFrameHeight(name, ev.tileId));
    }
    if (g.playerBalloonId > 0) {
        int cx = characterScreenX(g, g.playerMv.realX) - shakeX;
        int bottom = characterScreenY(g, g.playerMv.realY) - jumpArcOf(g.playerMv);
        std::string name;
        if (g.playerMv.hasGraphic) {
            name = g.playerMv.graphicName;
        } else {
            const rpg::Actor *actor = g.db.actor(g.party.empty() ? 1 : g.party[0]);
            if (actor) name = actor->characterName;
        }
        drawBalloon(g.playerBalloonId, g.playerBalloonTimer, cx, bottom,
                    spriteFrameHeight(name, 0));
    }

    // Animation cells belong to the character sprites, above the tile view.
    drawAnimations(g);

    // VX applies the screen tone to the map viewport, then draws weather and
    // pictures over it.
    drawTint(g);
    drawPictures(g);
    drawWeather(g);
}

void Renderer::drawParallax(game::Game &g) {
    if (!sdl_ || !g.map || g.map->parallaxName.empty()) return;
    SDL_Texture *tex = texture("Parallaxes", g.map->parallaxName);
    if (!tex) return;
    int bw = 0, bh = 0;
    SDL_QueryTexture(tex, nullptr, nullptr, &bw, &bh);
    if (bw <= 0 || bh <= 0) return;
    const rpg::MapData &m = *g.map;
    // Game_Map#calc_parallax_x / calc_parallax_y. Ruby integer division
    // rounds down, also for negative scroll positions.
    auto floorDiv = [](long long a, long long b) {
        long long q = a / b;
        if (a % b != 0 && ((a < 0) != (b < 0))) --q;
        return q;
    };
    bool loopH = m.scrollType == 2 || m.scrollType == 3;
    bool loopV = m.scrollType == 1 || m.scrollType == 3;
    int ox = 0, oy = 0;
    if (m.parallaxLoopX) {
        ox = static_cast<int>(floorDiv(g.parallaxX, 16));
    } else if (!loopH) {
        int w1 = bw - 544, w2 = m.width * 32 - 544;
        if (w1 > 0 && w2 > 0)
            ox = static_cast<int>(floorDiv(floorDiv(1LL * g.parallaxX * w1, w2), 8));
    }
    if (m.parallaxLoopY) {
        oy = static_cast<int>(floorDiv(g.parallaxY, 16));
    } else if (!loopV) {
        int h1 = bh - 416, h2 = m.height * 32 - 416;
        if (h1 > 0 && h2 > 0)
            oy = static_cast<int>(floorDiv(floorDiv(1LL * g.parallaxY * h1, h2), 8));
    }
    // Plane: the bitmap repeats over the view, scrolled left/up by ox/oy.
    int startX = -((ox % bw + bw) % bw);
    int startY = -((oy % bh + bh) % bh);
    for (int y = startY; y < 416; y += bh) {
        if (y + bh <= 0) continue;
        for (int x = startX; x < 544; x += bw) {
            if (x + bw <= 0) continue;
            SDL_Rect dst{x, y, bw, bh};
            SDL_RenderCopy(sdl_, tex, nullptr, &dst);
        }
    }
}

void Renderer::drawAnimations(game::Game &g) {
    if (!sdl_ || g.animations.empty()) return;
    int shakeX = static_cast<int>(std::lround(g.shake));
    for (const game::Game::ActiveAnimation &aa : g.animations) {
        const rpg::Animation *a = g.db.animation(aa.animationId);
        if (!a || aa.frameIndex < 0 || aa.frameIndex >= static_cast<int>(a->frames.size()))
            continue;
        int cx = 0, bottom = 0, height = kTile, opacity = 255;
        if (aa.target == 0) {
            if (g.playerMv.transparent) continue;
            std::string name;
            if (g.playerMv.hasGraphic) {
                name = g.playerMv.graphicName;
            } else {
                const rpg::Actor *actor = g.db.actor(g.party.empty() ? 1 : g.party[0]);
                if (actor) name = actor->characterName;
            }
            cx = characterScreenX(g, g.playerMv.realX) - shakeX;
            bottom = characterScreenY(g, g.playerMv.realY) - jumpArcOf(g.playerMv);
            height = spriteFrameHeight(name, 0);
            opacity = g.playerMv.opacity;
        } else {
            const game::RuntimeEvent *ev = g.eventById(aa.target);
            if (!ev || ev->erased || !ev->page || ev->mv.transparent) continue;
            std::string name = ev->mv.hasGraphic ? ev->mv.graphicName : ev->page->characterName;
            cx = characterScreenX(g, ev->mv.realX) - shakeX;
            bottom = characterScreenY(g, ev->mv.realY) - jumpArcOf(ev->mv);
            height = spriteFrameHeight(name, ev->page->tileId);
            opacity = ev->mv.opacity;
        }
        // Sprite_Character#animation_ox / animation_oy: the animation starts at
        // the centre of the character sprite (or the head / feet, or the screen).
        int ox = cx, oy = bottom - height / 2;
        if (a->position == 0) oy -= height / 2;
        else if (a->position == 2) oy += height / 2;
        else if (a->position == 3) {
            ox = 272;
            oy = 208;
        }
        for (const rpg::Animation::Cell &cell : a->frames[aa.frameIndex].cells) {
            if (cell.pattern < 0) continue;
            bool second = cell.pattern >= 100;
            const std::string &name = second ? a->animation2Name : a->animation1Name;
            if (name.empty()) continue;
            SDL_Texture *tex = texture("Animations", name);
            if (!tex) continue;
            int pat = cell.pattern % 100;
            // VX animation sheets: 192x192 cells, 5 cells per row.
            SDL_Rect src{(pat % 5) * 192, (pat / 5) * 192, 192, 192};
            int w = std::max(1, 192 * cell.zoom / 100);
            SDL_Rect dst{ox + cell.x - w / 2, oy + cell.y - w / 2, w, w};
            int alpha = std::max(0, std::min(255, cell.opacity * opacity / 255));
            SDL_BlendMode saved = SDL_BLENDMODE_BLEND;
            SDL_GetTextureBlendMode(tex, &saved);
            SDL_SetTextureAlphaMod(tex, static_cast<Uint8>(alpha));
            // Additive blend (1) is used by battle effects; subtract (2) is
            // not used by this game's animations.
            if (cell.blend == 1) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_ADD);
            SDL_RenderCopyEx(sdl_, tex, &src, &dst, static_cast<double>(cell.angle), nullptr,
                             cell.flip == 1 ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE);
            SDL_SetTextureBlendMode(tex, saved);
            SDL_SetTextureAlphaMod(tex, 255);
        }
    }
}

void Renderer::drawTint(game::Game &g) {
    if (!sdl_) return;
    const SDL_Rect all{0, 0, 544, 416};
    SDL_BlendMode saved = SDL_BLENDMODE_BLEND;
    SDL_GetRenderDrawBlendMode(sdl_, &saved);
    auto clamp = [](double v) {
        return static_cast<Uint8>(std::lround(std::max(0.0, std::min(255.0, v))));
    };
    // Positive channels add light; negative channels scale it down.
    int addR = static_cast<int>(clamp(g.tone.r));
    int addG = static_cast<int>(clamp(g.tone.g));
    int addB = static_cast<int>(clamp(g.tone.b));
    if (addR > 0 || addG > 0 || addB > 0) {
        SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_ADD);
        SDL_SetRenderDrawColor(sdl_, static_cast<Uint8>(addR), static_cast<Uint8>(addG),
                               static_cast<Uint8>(addB), 255);
        SDL_RenderFillRect(sdl_, &all);
    }
    int mulR = static_cast<int>(clamp(255.0 + g.tone.r));
    int mulG = static_cast<int>(clamp(255.0 + g.tone.g));
    int mulB = static_cast<int>(clamp(255.0 + g.tone.b));
    if (mulR < 255 || mulG < 255 || mulB < 255) {
        SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_MOD);
        SDL_SetRenderDrawColor(sdl_, static_cast<Uint8>(mulR), static_cast<Uint8>(mulG),
                               static_cast<Uint8>(mulB), 255);
        SDL_RenderFillRect(sdl_, &all);
    }
    SDL_SetRenderDrawBlendMode(sdl_, saved);
}

void Renderer::drawBalloon(int balloonId, int timer, int cx, int bottom, int height) {
    SDL_Texture *tex = texture("System", "Balloon");
    if (!tex) return;
    // Sprite_Character: the icon lives for 8*8 + 12 = 76 ticks. Each of the 8
    // frames takes 8 ticks; the last frame stays for the 12 tick wait.
    int elapsed = std::max(1, timer);
    int remaining = 76 - elapsed;
    int frame = 7;
    if (remaining >= 12) frame = 7 - (remaining - 12) / 8;
    frame = std::max(0, std::min(7, frame));
    SDL_Rect src{frame * 32, (std::max(1, std::min(balloonId, 10)) - 1) * 32, 32, 32};
    SDL_Rect dst{cx - 16, bottom - height - 32, 32, 32};
    SDL_RenderCopy(sdl_, tex, &src, &dst);
}

void Renderer::drawPictures(game::Game &g) {
    for (const auto &kv : g.pictures) {
        const game::Game::PictureState &p = kv.second;
        SDL_Texture *tex = texture("Pictures", p.name);
        if (!tex) continue;
        int tw = 0, th = 0;
        SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
        double zx = p.zoomX / 100.0, zy = p.zoomY / 100.0;
        int w = static_cast<int>(std::lround(tw * zx));
        int h = static_cast<int>(std::lround(th * zy));
        if (w <= 0 || h <= 0) continue;
        int dx = static_cast<int>(std::lround(p.origin == 1 ? p.x - w / 2.0 : p.x));
        int dy = static_cast<int>(std::lround(p.origin == 1 ? p.y - h / 2.0 : p.y));
        int alpha = static_cast<int>(std::max(0.0, std::min(255.0, p.opacity)));
        SDL_SetTextureAlphaMod(tex, static_cast<Uint8>(alpha));
        // SDL can scale by multiply but not add, so positive tone values are
        // approximated by leaving the channel alone.
        SDL_SetTextureColorMod(tex, static_cast<Uint8>(std::max(0.0, 255.0 + std::min(0.0, p.tone.r))),
                               static_cast<Uint8>(std::max(0.0, 255.0 + std::min(0.0, p.tone.g))),
                               static_cast<Uint8>(std::max(0.0, 255.0 + std::min(0.0, p.tone.b))));
        SDL_BlendMode saved = SDL_BLENDMODE_BLEND;
        SDL_GetTextureBlendMode(tex, &saved);
        SDL_SetTextureBlendMode(tex, p.blend == 1 ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND);
        SDL_Rect dst{dx, dy, w, h};
        SDL_RenderCopyEx(sdl_, tex, nullptr, &dst, p.angle, nullptr, SDL_FLIP_NONE);
        SDL_SetTextureBlendMode(tex, saved);
        SDL_SetTextureAlphaMod(tex, 255);
        SDL_SetTextureColorMod(tex, 255, 255, 255);
    }
}

namespace {
uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
} // namespace

void Renderer::drawWeather(game::Game &g) {
    if (g.weatherType == 0 || g.weatherPower <= 0) return;
    const int viewW = 544, viewH = 416;
    if (g.weatherType == 3) {   // snow
        // VX shows at most 40 particles, 4 per power step.
        int count = std::min(40, 4 * (g.weatherPower + 1));
        SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(sdl_, 240, 245, 255, 200);
        for (int i = 0; i < count; ++i) {
            int sx = static_cast<int>(hash32(static_cast<uint32_t>(i) * 2654435761U) % viewW);
            int speed = 1 + static_cast<int>(hash32(static_cast<uint32_t>(i) * 977U + 3) % 2);
            int base = static_cast<int>(hash32(static_cast<uint32_t>(i) * 131U + 17) % viewH);
            int y = (base + g.frameCount * speed) % (viewH + 20) - 10;
            int x = (sx + static_cast<int>(std::sin((g.frameCount + i * 13) * 0.05) * 8) + viewW) % viewW;
            SDL_Rect flake{x, y, 2, 2};
            SDL_RenderFillRect(sdl_, &flake);
        }
        return;
    }
    // Rain and storm: slanted falling lines.
    int count = std::min(40, 4 * (g.weatherPower + 1));
    int len = g.weatherType == 2 ? 24 : 12;   // storm streaks are longer
    SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(sdl_, 190, 210, 255, 150);
    for (int i = 0; i < count; ++i) {
        int sx = static_cast<int>(hash32(static_cast<uint32_t>(i) * 2654435761U) % (viewW + 40)) - 20;
        int speed = 12 + static_cast<int>(hash32(static_cast<uint32_t>(i) * 733U + 5) % 8);
        int base = static_cast<int>(hash32(static_cast<uint32_t>(i) * 193U + 11) % (viewH + 40));
        int y = (base + g.frameCount * speed) % (viewH + 40) - 20;
        int x = (sx - (y / 4)) % (viewW + 40);
        if (x < 0) x += viewW + 40;
        x -= 20;
        SDL_RenderDrawLine(sdl_, x, y, x - len / 4, y + len);
    }
}

SDL_Color Renderer::textColor(int index) {
    SDL_Color fallback{235, 235, 245, 255};
    if (!assets_) return fallback;
    const asset::Image *skin = assets_->image("System", "Window");
    if (!skin || !skin->valid()) return fallback;
    int x = 64 + (index % 8) * 8;
    int y = 96 + (index / 8) * 8;
    if (x < 0 || y < 0 || x >= skin->width || y >= skin->height) return fallback;
    const uint8_t *p = &skin->rgba[(static_cast<size_t>(y) * skin->width + x) * 4];
    return SDL_Color{p[0], p[1], p[2], 255};
}

void Renderer::drawWindow(int x, int y, int w, int h, int opacity) {
    if (!sdl_) return;
    if (!skinReady_) {
        skinReady_ = true;
        skin_ = texture("System", "Window");
    }
    if (!skin_) {
        SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(sdl_, 20, 30, 70, 210);
        SDL_Rect box{x, y, w, h};
        SDL_RenderFillRect(sdl_, &box);
        SDL_SetRenderDrawColor(sdl_, 220, 230, 255, 255);
        SDL_RenderDrawRect(sdl_, &box);
        return;
    }
    SDL_Rect src, dst;
    // Background 1 stretched inside the frame, then the pattern tiled over it.
    SDL_SetTextureAlphaMod(skin_, static_cast<Uint8>(std::max(0, std::min(opacity, 255))));
    src = SDL_Rect{0, 0, 64, 64};
    dst = SDL_Rect{x + 2, y + 2, w - 4, h - 4};
    SDL_RenderCopy(sdl_, skin_, &src, &dst);
    for (int ty = y + 2; ty < y + h - 2; ty += 64) {
        for (int tx = x + 2; tx < x + w - 2; tx += 64) {
            int cw = std::min(64, x + w - 2 - tx);
            int ch = std::min(64, y + h - 2 - ty);
            src = SDL_Rect{0, 64, cw, ch};
            dst = SDL_Rect{tx, ty, cw, ch};
            SDL_RenderCopy(sdl_, skin_, &src, &dst);
        }
    }
    SDL_SetTextureAlphaMod(skin_, 255);
    // 9-slice frame from the top-right quadrant (corners 16x16).
    auto blit = [&](int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh) {
        if (dw <= 0 || dh <= 0) return;
        SDL_Rect s{sx, sy, sw, sh};
        SDL_Rect d{dx, dy, dw, dh};
        SDL_RenderCopy(sdl_, skin_, &s, &d);
    };
    blit(64, 0, 16, 16, x, y, 16, 16);
    blit(112, 0, 16, 16, x + w - 16, y, 16, 16);
    blit(64, 48, 16, 16, x, y + h - 16, 16, 16);
    blit(112, 48, 16, 16, x + w - 16, y + h - 16, 16, 16);
    blit(80, 0, 32, 16, x + 16, y, w - 32, 16);
    blit(80, 48, 32, 16, x + 16, y + h - 16, w - 32, 16);
    blit(64, 16, 16, 32, x, y + 16, 16, h - 32);
    blit(112, 16, 16, 32, x + w - 16, y + 16, 16, h - 32);
}

void Renderer::drawTextScaled(int x, int topY, const std::string &utf8, const SDL_Color &color,
                              float scale, float ascent, std::map<int, Glyph> &glyphs,
                              int maxChars) {
    if (!sdl_ || !fontReady_ || !fontInfo_) return;
    auto *info = static_cast<stbtt_fontinfo *>(fontInfo_);
    int cursorX = x;
    int baseline = static_cast<int>(std::lround(static_cast<float>(topY) + ascent)) + 2;
    int shown = 0;
    size_t pos = 0;
    while (pos < utf8.size()) {
        if (maxChars >= 0 && shown >= maxChars) break;
        int cp = nextCodepoint(utf8, pos);
        ++shown;
        auto it = glyphs.find(cp);
        if (it == glyphs.end()) {
            Glyph glyph;
            glyph.advance = glyphAdvance(cp, scale);
            int w = 0, h = 0, xoff = 0, yoff = 0;
            unsigned char *bitmap = stbtt_GetCodepointBitmap(info, 0, scale, cp, &w, &h,
                                                            &xoff, &yoff);
            if (bitmap && w > 0 && h > 0) {
                std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4);
                for (int i = 0; i < w * h; ++i) {
                    rgba[i * 4 + 0] = 255;
                    rgba[i * 4 + 1] = 255;
                    rgba[i * 4 + 2] = 255;
                    rgba[i * 4 + 3] = bitmap[i];
                }
                glyph.texture = SDL_CreateTexture(sdl_, SDL_PIXELFORMAT_ABGR8888,
                                                  SDL_TEXTUREACCESS_STATIC, w, h);
                if (glyph.texture) {
                    SDL_UpdateTexture(glyph.texture, nullptr, rgba.data(), w * 4);
                    SDL_SetTextureBlendMode(glyph.texture, SDL_BLENDMODE_BLEND);
                    glyph.width = w;
                    glyph.height = h;
                }
            }
            if (bitmap) stbtt_FreeBitmap(bitmap, nullptr);
            glyph.xoff = xoff;
            glyph.yoff = yoff;
            it = glyphs.emplace(cp, glyph).first;
        }
        const Glyph &glyph = it->second;
        if (glyph.texture) {
            SDL_SetTextureColorMod(glyph.texture, color.r, color.g, color.b);
            SDL_SetTextureAlphaMod(glyph.texture, color.a);
            SDL_Rect dst{cursorX + glyph.xoff, baseline + glyph.yoff, glyph.width, glyph.height};
            SDL_RenderCopy(sdl_, glyph.texture, nullptr, &dst);
        }
        cursorX += glyph.advance;
    }
}

void Renderer::drawText(int x, int topY, const std::string &utf8, const SDL_Color &color,
                        int maxChars) {
    drawTextScaled(x, topY, utf8, color, fontScale_, ascent_, glyphs_, maxChars);
}

int Renderer::glyphAdvance(int codepoint, float scale) const {
    if (!fontInfo_) return 0;
    const int quantized = static_cast<int>(std::lround(scale * 10000.0f));
    const std::pair<int, int> key{codepoint, quantized};
    auto it = advanceCache_.find(key);
    if (it != advanceCache_.end()) return it->second;
    auto *info = static_cast<stbtt_fontinfo *>(fontInfo_);
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(info, codepoint, &adv, &lsb);
    const int width = static_cast<int>(std::lround(adv * scale));
    advanceCache_.emplace(key, width);
    return width;
}

int Renderer::textWidthScaled(const std::string &utf8, float scale) const {
    if (!fontInfo_) return 0;
    int width = 0;
    size_t pos = 0;
    while (pos < utf8.size()) {
        int cp = nextCodepoint(utf8, pos);
        width += glyphAdvance(cp, scale);
    }
    return width;
}

int Renderer::textWidth(const std::string &utf8) const {
    return textWidthScaled(utf8, fontScale_);
}

// Menu lines use the normal 16 px font and drop to 12 px only when the line
// would overflow its box (for example the F1 footer hints).
void Renderer::drawTextFitted(int x, int topY, int maxWidth, const std::string &utf8,
                              const SDL_Color &color) {
    if (!sdl_ || !fontReady_ || !fontInfo_) return;
    if (smallReady_ && maxWidth > 0 && textWidth(utf8) > maxWidth) {
        if (textWidthScaled(utf8, smallScale_) <= maxWidth) {
            drawTextScaled(x, topY + 2, utf8, color, smallScale_, smallAscent_, smallGlyphs_);
            return;
        }
        // Too long even at 12 px: cut on a UTF-8 boundary and add "..". The
        // widths add up, so one pass finds the same last fitting codepoint as
        // the old trim-one-byte-at-a-time loop.
        const int dotsWidth = textWidthScaled("..", smallScale_);
        size_t pos = 0, keep = 0;
        int prefixWidth = 0;
        while (pos < utf8.size()) {
            int cp = nextCodepoint(utf8, pos);
            int advance = glyphAdvance(cp, smallScale_);
            if (prefixWidth + advance + dotsWidth > maxWidth) break;
            prefixWidth += advance;
            keep = pos;
        }
        drawTextScaled(x, topY + 2, utf8.substr(0, keep) + "..", color, smallScale_,
                       smallAscent_, smallGlyphs_);
        return;
    }
    drawText(x, topY, utf8, color);
}

void Renderer::drawMessage(game::Game &g) {
    if (!sdl_) return;
    if (!g.messageBox.active && !g.choiceBox.active) return;
    // Window_Message: (0, 288, 544, 128), padding 16, four lines of 24 pixels.
    // reset_window moves it to y = 0 (top), 144 (middle) or 288 (bottom).
    const int wx = 0, ww = 544, wh = 128;
    const int pos = g.messageBox.position;
    const int wy = pos == 0 ? 0 : (pos == 1 ? 144 : 288);
    const int bg = g.messageBox.background;   // 0 window, 1 dim, 2 transparent
    if (bg == 0) {
        drawWindow(wx, wy, ww, wh, 210);
    } else if (bg == 1) {
        // "Dim": darken the screen behind the text instead of a window.
        SDL_BlendMode savedMode = SDL_BLENDMODE_BLEND;
        SDL_GetRenderDrawBlendMode(sdl_, &savedMode);
        SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(sdl_, 0, 0, 0, 120);
        SDL_Rect all{0, 0, 544, 416};
        SDL_RenderFillRect(sdl_, &all);
        SDL_SetRenderDrawBlendMode(sdl_, savedMode);
    }
    SDL_Color normal = textColor(0);
    if (g.messageBox.active) {
        int textX = wx + 16;
        int contentW = game::kMessageTextWidth;
        if (!g.messageBox.faceName.empty()) {
            SDL_Texture *face = texture("Faces", g.messageBox.faceName);
            if (face) {
                int idx = std::max(0, std::min(g.messageBox.faceIndex, 7));
                SDL_Rect src{(idx % 4) * 96, (idx / 4) * 96, 96, 96};
                SDL_Rect dst{wx + 16, wy + 16, 96, 96};
                SDL_RenderCopy(sdl_, face, &src, &dst);
                textX = wx + 16 + 112;   // Window_Message: @contents_x = 112
                contentW = game::kMessageFaceTextWidth;
            }
        }
        int remaining = g.messageBox.done ? -1 : g.messageBox.charsShown;
        const auto &lines = g.messageBox.lines;
        for (int i = 0; i < 4; ++i) {
            int li = g.messageBox.page + i;
            if (li >= static_cast<int>(lines.size())) break;
            const std::string &line = lines[li];
            int lineX = textX;
            // Lines the game pads with spaces to centre them are centred here
            // by their real text width.
            if (li < static_cast<int>(g.messageBox.centerLine.size()) &&
                g.messageBox.centerLine[li]) {
                int w = textWidth(line);
                lineX = textX + std::max(0, (contentW - w) / 2);
            }
            drawText(lineX, wy + 16 + i * 24, line, normal, remaining);
            if (remaining >= 0) {
                remaining -= codepointCount(line);
                if (remaining <= 0) remaining = 0;
            }
        }
        if (g.numberInput.active) {
            // Window_NumberInput sits inside the message window, one text row
            // below the last line. Digits start at contents x = 24, 16 wide;
            // index 0 is the leftmost (most significant) digit.
            const auto &ni = g.numberInput;
            int digits = std::max(1, std::min(ni.digits, 6));
            int linesUsed = std::min(4, static_cast<int>(lines.size()) - g.messageBox.page);
            if (linesUsed < 0) linesUsed = 0;
            int baseX = wx + (g.messageBox.faceName.empty() ? 0 : 112) + 16 + 24;
            int rowY = wy + 16 + linesUsed * 24;
            char buf[16];
            std::snprintf(buf, sizeof buf, "%0*d", digits, ni.number);
            std::string s(buf);
            for (int i = 0; i < digits && i < static_cast<int>(s.size()); ++i) {
                std::string ch(1, s[i]);
                int cellX = baseX + i * 16;
                drawText(cellX + (16 - textWidth(ch)) / 2, rowY, ch, normal);
            }
            int idx = std::max(0, std::min(ni.index, digits - 1));
            drawCursorRect(baseX + idx * 16, rowY, 16, 24, 255, g.frameCount);
        } else if (g.messageBox.done) {
            // Window_VX pause sign: 2x2 frames at (96, 64) of the windowskin,
            // at the bottom centre of the window. It is drawn for every
            // background, including the transparent background 2.
            if (!skinReady_) {
                skinReady_ = true;
                skin_ = texture("System", "Window");
            }
            if (skin_) {
                int wait = std::max(0, g.messageBox.pauseFrames);
                int phase = (wait / 16) % 4;
                int alpha = std::min(255, wait * 32);
                SDL_Rect src{96 + (phase % 2) * 16, 64 + (phase / 2) * 16, 16, 16};
                SDL_Rect dst{wx + ww / 2 - 8, wy + wh - 16, 16, 16};
                SDL_SetTextureAlphaMod(skin_, static_cast<Uint8>(alpha));
                SDL_RenderCopy(sdl_, skin_, &src, &dst);
                SDL_SetTextureAlphaMod(skin_, 255);
            }
        }
    }
    if (g.choiceBox.active) {
        const auto &options = g.choiceBox.options;
        for (int i = 0; i < static_cast<int>(options.size()) && i < 4; ++i) {
            int rowY = wy + 16 + i * 24;
            if (i == g.choiceBox.cursor) drawCursorRect(wx + 12, rowY, ww - 24, 24, 255, g.frameCount);
            // Choice labels stay on one row; long translations use the 12 px
            // font and are cut with ".." when they still do not fit.
            drawTextFitted(wx + 32, rowY, ww - 48, options[i], normal);
        }
        // Options below the fourth are shown as a simple count marker.
        if (options.size() > 4) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "+%d", static_cast<int>(options.size()) - 4);
            drawText(wx + ww - 48, wy + 16 + 3 * 24, buf, normal);
        }
    }
}

void Renderer::drawTitle(game::Game &g, int cursor, bool continueEnabled, int openness) {
    if (!sdl_) return;
    const SDL_Rect all{0, 0, 544, 416};
    SDL_Texture *title = texture("System", "Title");
    if (title) {
        SDL_RenderCopy(sdl_, title, nullptr, &all);
    } else {
        drawWindow(0, 0, 544, 416, 255);
        drawText(40, 60, g.db.system.gameTitle, textColor(0));
    }

    // Window_Command: width 172, three rows of 24 plus 32, at (186, 288).
    int open = std::max(0, std::min(openness, 255));
    if (open <= 0) return;
    const int wx = (544 - 172) / 2, wy = 288, ww = 172, wh = 104;
    drawWindow(wx, wy, ww, wh, 210 * open / 255);
    if (open >= 250)
        drawCursorRect(wx + 16, wy + 16 + cursor * 24, ww - 32, 24, open, g.frameCount);
    const std::string items[3] = {g.localizeText(g.db.system.newGameLabel),
                                  g.localizeText(g.db.system.continueLabel),
                                  g.localizeText(g.db.system.shutdownLabel)};
    SDL_Color base = textColor(0);
    for (int i = 0; i < 3; ++i) {
        SDL_Color color = base;
        if (i == 1 && !continueEnabled) color.a = 128;
        color.a = static_cast<Uint8>(color.a * open / 255);
        drawTextFitted(wx + 20, wy + 16 + i * 24, ww - 28, items[i], color);
    }
}

void Renderer::drawDebug(game::Game &g, const DebugInfo &info) {
    if (!sdl_) return;
    std::vector<std::string> lines;
    char buf[256];
    std::snprintf(buf, sizeof buf, "FPS %.1f   work %.2f ms (max %.2f)%s", info.fps, info.frameMs,
                  info.maxFrameMs, info.fastForward ? "  [fast]" : "");
    lines.push_back(buf);
    std::snprintf(buf, sizeof buf, "map %d \"%s\"  pos %d,%d dir %d  cam %.1f,%.1f", g.mapId,
                  g.map ? g.map->displayName.c_str() : "?", g.playerX, g.playerY, g.playerDir,
                  g.displayX / 256.0, g.displayY / 256.0);
    lines.push_back(buf);
    std::snprintf(buf, sizeof buf, "steps %llu  interp %s  msg %s bg %d pos %d %s  skip %s",
                  info.steps, g.mapInterp.running ? "on" : "off",
                  g.messageBox.active ? "on" : "off", g.messageBox.background,
                  g.messageBox.position, g.messageBox.done ? "done" : "typing",
                  g.skipActive() ? "ON" : "off");
    lines.push_back(buf);
    std::snprintf(buf, sizeof buf, "notMovable %d  speeded %d  skipRatio %d  fadeIO %d  sw313 %d 715 %d 716 %d",
                  g.isNotMovable ? 1 : 0, g.isSpeeded ? 1 : 0, g.speedRatioSkipActual,
                  g.fadeIOEventId, g.switches.size() > 313 && g.switches[313] ? 1 : 0,
                  g.switches.size() > 715 && g.switches[715] ? 1 : 0,
                  g.switches.size() > 716 && g.switches[716] ? 1 : 0);
    lines.push_back(buf);
    std::snprintf(buf, sizeof buf, "pictures %d  events %d  textures %d (%.1f MB, dyn %.1f MB) loads %llu evict %llu",
                  static_cast<int>(g.pictures.size()), static_cast<int>(g.events.size()),
                  static_cast<int>(textures_.size()), textureBytesTotal_ / 1048576.0,
                  dynamicBytes_ / 1048576.0, textureLoads_, textureEvictions_);
    lines.push_back(buf);
    std::snprintf(buf, sizeof buf, "glyphs %d  fade %.0f  flash %d  shake %.1f  transfer %d",
                  static_cast<int>(glyphs_.size()), g.fade, g.flashA, g.shake, g.transferPhase);
    lines.push_back(buf);

    const int lineH = 18;
    const int panelW = 520;
    const int panelH = 8 + static_cast<int>(lines.size()) * lineH;
    SDL_BlendMode savedMode = SDL_BLENDMODE_BLEND;
    SDL_GetRenderDrawBlendMode(sdl_, &savedMode);
    SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(sdl_, 0, 0, 0, 200);
    SDL_Rect panel{4, 4, panelW, panelH};
    SDL_RenderFillRect(sdl_, &panel);
    SDL_SetRenderDrawColor(sdl_, 120, 200, 255, 255);
    SDL_RenderDrawRect(sdl_, &panel);
    SDL_SetRenderDrawBlendMode(sdl_, savedMode);
    SDL_Color text{235, 240, 250, 255};
    for (size_t i = 0; i < lines.size(); ++i)
        drawText(12, 8 + static_cast<int>(i) * lineH, lines[i], text);
}

void Renderer::drawMenu(const std::string &title, const std::vector<std::string> &items, int cursor,
                        const std::string &footer, int pulseTick) {
    if (!sdl_) return;
    // Menus longer than 11 rows scroll around the cursor (the controls menu).
    const int maxRows = 11;
    const int total = static_cast<int>(items.size());
    const int rows = std::min(total, maxRows);
    int top = 0;
    if (total > maxRows) top = std::max(0, std::min(cursor - rows / 2, total - rows));
    const int ww = 420, wh = 60 + rows * 26 + 30;
    const int wx = (544 - ww) / 2, wy = (416 - wh) / 2;
    drawWindow(wx, wy, ww, wh, 245);
    SDL_Color normal = textColor(0);
    const bool scrolls = total > rows;
    drawTextFitted(wx + 20, wy + 14, ww - 40, title, normal);
    for (int r = 0; r < rows; ++r) {
        int i = top + r;
        if (i >= total) break;
        int rowY = wy + 44 + r * 26;
        if (i == cursor) drawCursorRect(wx + 12, rowY, ww - 24, 24, 255, pulseTick);
        drawTextFitted(wx + 32, rowY, ww - 44 - (scrolls ? 14 : 0), items[i], normal);
    }
    if (scrolls) {
        if (top > 0) drawText(wx + ww - 22, wy + 44, "^", normal);
        if (top + rows < total) drawText(wx + ww - 22, wy + 44 + (rows - 1) * 26, "v", normal);
    }
    drawTextFitted(wx + 20, wy + wh - 26, ww - 40, footer, normal);
}

SDL_Texture *Renderer::fileTexture(const std::string &path) {
    if (!sdl_ || path.empty()) return nullptr;
    auto it = fileImages_.find(path);
    if (it != fileImages_.end()) {
        if (it->second.texture) it->second.lastUsed = ++fileImageUses_;
        return it->second.texture;
    }
    std::vector<uint8_t> data;
    std::string error;
    asset::Image image;
    SDL_Texture *tex = nullptr;
    if (asset::readFile(path, data, error) && asset::decodePng(data, image, error) &&
        image.valid()) {
        tex = SDL_CreateTexture(sdl_, SDL_PIXELFORMAT_ABGR8888,
                                SDL_TEXTUREACCESS_STATIC, image.width, image.height);
    }
    if (!tex) {
        fileImages_[path] = {};
        return nullptr;
    }
    SDL_UpdateTexture(tex, nullptr, image.rgba.data(), image.width * 4);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    fileImages_[path] = {tex, ++fileImageUses_};
    // Save-slot thumbnails are 326x249 RGBA (325 KB each). Keep only the 40
    // most recently used images so a long scroll does not hold every slot in
    // video memory at once.
    trimFileImages();
    return tex;
}

void Renderer::trimFileImages() {
    while (fileImageCount() > kFileImageCacheLimit) {
        auto oldest = fileImages_.end();
        for (auto it = fileImages_.begin(); it != fileImages_.end(); ++it) {
            if (!it->second.texture) continue;
            if (oldest == fileImages_.end() || it->second.lastUsed < oldest->second.lastUsed)
                oldest = it;
        }
        if (oldest == fileImages_.end()) return;
        SDL_DestroyTexture(oldest->second.texture);
        fileImages_.erase(oldest);
    }
}

void Renderer::prefetchFileImage(const std::string &path) { (void)fileTexture(path); }

bool Renderer::hasFileImage(const std::string &path) const {
    return !path.empty() && fileImages_.find(path) != fileImages_.end();
}

size_t Renderer::fileImageCount() const {
    size_t count = 0;
    for (const auto &kv : fileImages_)
        if (kv.second.texture) ++count;
    return count;
}

void Renderer::clearFileImages() {
    for (auto &kv : fileImages_)
        if (kv.second.texture) SDL_DestroyTexture(kv.second.texture);
    fileImages_.clear();
    fileImageUses_ = 0;
    ++fileImageGeneration_;
}

void Renderer::drawMenuBackdrop(int alpha) {
    if (!sdl_) return;
    SDL_BlendMode saved = SDL_BLENDMODE_BLEND;
    SDL_GetRenderDrawBlendMode(sdl_, &saved);
    SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(sdl_, 0, 0, 0, static_cast<Uint8>(std::max(0, std::min(alpha, 255))));
    SDL_Rect all{0, 0, 544, 416};
    SDL_RenderFillRect(sdl_, &all);
    SDL_SetRenderDrawBlendMode(sdl_, saved);
}

void Renderer::drawCursorRow(int x, int y, int w, int h, int pulseTick) {
    drawCursorRect(x, y, w, h, 255, pulseTick);
}

// RGSS2 Window_Selectable cursor pulse: a 32-frame cycle, alpha stepping by 8
// from 255 down to 127 and back up to 255.
int Renderer::cursorAlpha(int pulseTick, int baseAlpha) {
    int i = ((pulseTick % 32) + 32) % 32;
    int pulse = i <= 16 ? 0xFF - i * 8 : 0x7F + (i - 16) * 8;
    return std::max(0, std::min(baseAlpha, 255)) * pulse / 255;
}

void Renderer::drawCursorRect(int x, int y, int w, int h, int alpha, int pulseTick) {
    if (!sdl_ || w <= 0 || h <= 0) return;
    if (pulseTick >= 0) alpha = cursorAlpha(pulseTick, alpha);
    if (!skinReady_) {
        skinReady_ = true;
        skin_ = texture("System", "Window");
    }
    if (!skin_) {
        SDL_BlendMode saved = SDL_BLENDMODE_BLEND;
        SDL_GetRenderDrawBlendMode(sdl_, &saved);
        SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
        int fillAlpha = std::max(0, std::min(alpha, 255)) * 90 / 255;
        SDL_SetRenderDrawColor(sdl_, 120, 170, 255, static_cast<Uint8>(std::max(1, fillAlpha)));
        SDL_Rect box{x, y, w, h};
        SDL_RenderFillRect(sdl_, &box);
        SDL_SetRenderDrawBlendMode(sdl_, saved);
        return;
    }
    const int sx = 64, sy = 64, sw = 32, sh = 32, border = 2;
    SDL_SetTextureAlphaMod(skin_, static_cast<Uint8>(std::max(0, std::min(alpha, 255))));
    if (w < border * 2 || h < border * 2) {
        // Too small for the frame: fall back to a plain stretch.
        SDL_Rect src{sx, sy, sw, sh};
        SDL_Rect dst{x, y, w, h};
        SDL_RenderCopy(sdl_, skin_, &src, &dst);
        SDL_SetTextureAlphaMod(skin_, 255);
        return;
    }
    auto blit = [&](int srcX, int srcY, int srcW, int srcH, int dstX, int dstY, int dstW, int dstH) {
        if (srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) return;
        SDL_Rect s{srcX, srcY, srcW, srcH};
        SDL_Rect d{dstX, dstY, dstW, dstH};
        SDL_RenderCopy(sdl_, skin_, &s, &d);
    };
    // Corners stay 2x2, the sides stretch along one axis, the centre along both.
    blit(sx, sy, border, border, x, y, border, border);
    blit(sx + sw - border, sy, border, border, x + w - border, y, border, border);
    blit(sx, sy + sh - border, border, border, x, y + h - border, border, border);
    blit(sx + sw - border, sy + sh - border, border, border, x + w - border, y + h - border,
         border, border);
    blit(sx + border, sy, sw - border * 2, border, x + border, y, w - border * 2, border);
    blit(sx + border, sy + sh - border, sw - border * 2, border, x + border, y + h - border,
         w - border * 2, border);
    blit(sx, sy + border, border, sh - border * 2, x, y + border, border, h - border * 2);
    blit(sx + sw - border, sy + border, border, sh - border * 2, x + w - border, y + border,
         border, h - border * 2);
    blit(sx + border, sy + border, sw - border * 2, sh - border * 2, x + border, y + border,
         w - border * 2, h - border * 2);
    SDL_SetTextureAlphaMod(skin_, 255);
}

static std::string playtimeText(int seconds) {
    if (seconds < 0) seconds = 0;
    int h = seconds / 3600;
    int m = (seconds / 60) % 60;
    int s = seconds % 60;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02d:%02d:%02d", h, m, s);
    return buf;
}

void Renderer::drawSaveScene(bool saving, int cursor, int topRow,
                             const game::Game::SaveSlotInfo &info, int phase,
                             int menuCursor, int promptCursor, int pulseTick) {
    if (!sdl_) return;
    drawMenuBackdrop(128);
    SDL_Color normal = textColor(0);
    drawWindow(0, 0, 544, 56, 220);
    const char *heading = saving ? "Save to which file slot?" : "Load from which file slot?";
    if (phase == 10 || phase == 11) heading = "Copy to which file slot?";
    else if (phase == 20 || phase == 21) heading = "Move to which file slot?";
    drawText(16, 16, heading, normal);

    const int rows = game::Game::kSaveRows;
    drawWindow(0, 56, 160, 360, 220);
    for (int r = 0; r < rows; ++r) {
        int slot = topRow + r;
        if (slot >= game::Game::kSaveSlots) break;
        int rowY = 56 + 16 + r * 24;
        if (slot == cursor) drawCursorRow(16, rowY, 128, 24, pulseTick);
        char buf[32];
        std::snprintf(buf, sizeof buf, "File %03d", slot + 1);
        drawText(20, rowY, buf, normal);
    }

    drawWindow(160, 56, 384, 360, 220);
    if (info.exists) {
        // Window_SaveFile preview: a 326x249 snapshot at contents (12,4).
        // The shadow is filled at contents (15,7)-(341,256). When the
        // snapshot bitmap exists, Bitmap#blur averages the contents as a 3x3
        // box with transparent outside pixels before the snapshot is blitted
        // over it. Drawing the 5x5 coverage bands gives the same halo:
        // alpha = 255 * hx * hy / 9, RGB stays (0,0,64). Without a bitmap the
        // hard shadow stays, as in Save_.rb.
        SDL_Texture *shot = info.screenshot.empty() ? nullptr : fileTexture(info.screenshot);
        SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
        if (shot) {
            struct Band { int at, len, cov; };
            const Band xBands[5] = {{190, 1, 1}, {191, 1, 2}, {192, 324, 3}, {516, 1, 2}, {517, 1, 1}};
            const Band yBands[5] = {{78, 1, 1}, {79, 1, 2}, {80, 247, 3}, {327, 1, 2}, {328, 1, 1}};
            for (const Band &yb : yBands) {
                for (const Band &xb : xBands) {
                    SDL_Rect r{xb.at, yb.at, xb.len, yb.len};
                    Uint8 alpha = static_cast<Uint8>((255 * xb.cov * yb.cov) / 9);
                    SDL_SetRenderDrawColor(sdl_, 0, 0, 64, alpha);
                    SDL_RenderFillRect(sdl_, &r);
                }
            }
        } else {
            SDL_Rect shadow{191, 79, 326, 249};
            SDL_SetRenderDrawColor(sdl_, 0, 0, 64, 255);
            SDL_RenderFillRect(sdl_, &shadow);
        }
        SDL_Rect dst{188, 76, 326, 249};
        if (shot) {
            SDL_RenderCopy(sdl_, shot, nullptr, &dst);
        } else {
            const std::string invalid = "Invalid image!";
            drawText(176 + (352 - textWidth(invalid)) / 2, 72 + 112, invalid, normal);
        }
        // Window_SaveFile#refresh draws the party sprites at contents (152, 296)
        // and the play time right-aligned at the bottom. It does not draw the
        // actor names or the map name.
        for (size_t i = 0; i < info.partyChars.size(); ++i) {
            const std::string &sheet = info.partyChars[i].first;
            if (sheet.empty()) continue;
            drawCharacter(sheet, info.partyChars[i].second, 2, 1,
                          176 + 152 + static_cast<int>(i) * 48, 72 + 296, 255, 0, false);
        }
        std::string pt = playtimeText(info.playtimeSec);
        drawText(176 + 312 - textWidth(pt), 72 + 304, pt, normal);
    } else {
        const std::string invalid = "Invalid save file!";
        drawText(176 + (352 - textWidth(invalid)) / 2, 72 + 296, invalid, normal);
    }

    // Save+ manager windows (Copy / Move / Delete / Cancel and the
    // Replace / Delete / Cancel prompts). They sit over the slot list.
    auto drawPopup = [&](const std::vector<std::string> &items, int selected) {
        // Save+: window.y = @command_window.cursor_rect.y + 50, clamped 50..270.
        int y = 50 + (cursor - topRow) * 24;
        y = std::max(50, std::min(y, 270));
        const int x = 140, w = 140, h = 32 + static_cast<int>(items.size()) * 24;
        drawWindow(x, y, w, h, 220);
        for (size_t i = 0; i < items.size(); ++i) {
            int rowY = y + 16 + static_cast<int>(i) * 24;
            if (static_cast<int>(i) == selected) drawCursorRow(x + 16, rowY, w - 32, 24, pulseTick);
            drawText(x + 20, rowY, items[i], normal);
        }
    };
    if (phase == 1) {
        drawPopup({"Copy", "Move", "Delete", "Cancel"}, menuCursor);
    } else if (phase == 11 || phase == 21) {
        drawPopup({"Replace", "Cancel"}, promptCursor);
    } else if (phase == 30) {
        drawPopup({"Delete", "Cancel"}, promptCursor);
    }
}

void Renderer::drawScreen(game::Game &g) {
    if (!sdl_) return;
    const SDL_Rect all{0, 0, 544, 416};
    SDL_SetRenderDrawBlendMode(sdl_, SDL_BLENDMODE_BLEND);
    if (g.flashA > 0) {
        SDL_SetRenderDrawColor(sdl_, static_cast<Uint8>(g.flashR), static_cast<Uint8>(g.flashG),
                               static_cast<Uint8>(g.flashB), static_cast<Uint8>(g.flashA));
        SDL_RenderFillRect(sdl_, &all);
    }
    // Game_Screen fade (viewport 3) and Graphics.brightness combine.
    double bright = std::max(0.0, std::min(255.0, g.fade)) *
                    std::max(0.0, std::min(255.0, g.graphicsBrightness)) / 255.0;
    if (bright < 254.5) {
        int a = static_cast<int>(std::lround(255.0 - bright));
        SDL_SetRenderDrawColor(sdl_, 0, 0, 0, static_cast<Uint8>(a));
        SDL_RenderFillRect(sdl_, &all);
    }
}

} // namespace render
