// Phase 2 renderer: VX tilemap, character sprites, windowskin and text.
//
// Tile decoding follows the RPG Maker VX (RGSS2) layout: B-E for tile ids
// 0..1023, A5 for 1536..1663, A1 2048..2815, A2 2816..4351, A3 4352..5887 and
// A4 5888..8191. Graphics come from the player's own Graphics/ folder.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <SDL.h>

#include "asset/asset.h"
#include "game/game.h"

namespace render {

struct Glyph {
    SDL_Texture *texture = nullptr;
    int width = 0, height = 0;
    int xoff = 0, yoff = 0;
    int advance = 0;
};

class Renderer {
public:
    ~Renderer();

    // `gameDir` holds Unifont.ttf; `assets` reads Graphics/ from the game copy.
    void init(SDL_Renderer *sdl, asset::Loader *assets, const std::string &gameDir);
    void shutdown();
    // Ages character and picture sheets by one rendered frame and frees the
    // least recently used sheets that are above the cache budget. Call once
    // per rendered frame, before drawing any screen.
    void beginFrame();
    // Returns the path of the first usable Unifont.ttf, or an empty string.
    // It uses the same lookup and validation as init().
    static std::string findFont(const std::string &gameDir);

    // Draws the map, events, the player, screen tone, pictures and weather.
    void drawMap(game::Game &g);
    // Draws the message/choice window.
    void drawMessage(game::Game &g);
    // Width in pixels of a line of text in the dialogue font (0 without a
    // loaded font). The client uses this to wrap long message lines.
    int textWidth(const std::string &utf8) const;
    // Draws the screen flash and fade. On the map screen it runs after
    // drawMap and before drawMessage, as in VX: the map and pictures fade,
    // but message text stays visible (needed by fade-out + text scenes).
    void drawScreen(game::Game &g);
    // Draws the title screen and its command window.
    void drawTitle(game::Game &g, int cursor, bool continueEnabled, int openness);
    // Draws a small panel with game and renderer numbers (F3).
    struct DebugInfo {
        double fps = 0.0;
        double frameMs = 0.0, maxFrameMs = 0.0;
        unsigned long long steps = 0;
        bool fastForward = false;
    };
    void drawDebug(game::Game &g, const DebugInfo &info);
    // Draws a simple list menu (used by the F1 settings and debug screens).
    // Long lines shrink to a 12 px font so they stay inside the window.
    // `pulseTick` is the frame counter for the RGSS2 cursor pulse.
    void drawMenu(const std::string &title, const std::vector<std::string> &items, int cursor,
                  const std::string &footer, int pulseTick = 0);

    // Save/Load screen (commands 352 and the title's Resume Adventure).
    // The client draws the map first, then calls drawMenuBackdrop to darken
    // it, then draws the save windows.
    void drawMenuBackdrop(int alpha = 128);
    // `phase`: 0 normal, 1 Save+ menu, 10 copy, 20 move, 11/21 overwrite
    // prompt (copy/move), 30 delete prompt.
    void drawSaveScene(bool saving, int cursor, int topRow,
                       const game::Game::SaveSlotInfo &info, int phase = 0,
                       int menuCursor = 0, int promptCursor = 0, int pulseTick = 0);
    // Save-slot thumbnails are read from the player's Saves/ folder, not from
    // the game copy. The cache keeps the most recently used images; clear it
    // when a slot is overwritten.
    void clearFileImages();
    // Decodes a save-slot thumbnail ahead of time, so a cursor move can show
    // it without a PNG decode on that frame. A cached path is only marked as
    // recently used; a missing or bad file is remembered until the next clear.
    void prefetchFileImage(const std::string &path);
    // True when the thumbnail is in the cache, loaded or known bad.
    bool hasFileImage(const std::string &path) const;
    // Number of loaded thumbnail textures.
    size_t fileImageCount() const;
    // Changes whenever the thumbnail cache is cleared or shut down.
    unsigned fileImageGeneration() const { return fileImageGeneration_; }
    // Save-slot thumbnails kept decoded at once (about 13 MB at 326x249).
    static constexpr size_t kFileImageCacheLimit = 40;

    size_t textureCount() const { return textures_.size(); }
    size_t textureBytes() const { return textureBytesTotal_; }
    size_t dynamicBytes() const { return dynamicBytes_; }
    unsigned long long textureLoads() const { return textureLoads_; }
    unsigned long long textureEvictions() const { return textureEvictions_; }
    size_t glyphCount() const { return glyphs_.size(); }

private:
    SDL_Texture *texture(const std::string &folder, const std::string &name);
    void rememberTexture(const std::string &folder, const std::string &name, SDL_Texture *tex);
    void trimTextures(const std::string &keep);
    int spriteFrameHeight(const std::string &name, int tileId);
    void ensureSheets();
    void drawTileId(int id, int dx, int dy, int frame);
    void drawQuadrant(SDL_Texture *sheet, int srcX, int srcY, int dx, int dy);
    void drawCharacter(const std::string &name, int index, int dir, int pattern, int cx, int bottom,
                       int opacity = 255, int blend = 0, bool tileOffset = true);
    void drawWindow(int x, int y, int w, int h, int opacity = 210);
    // VX cursor: the 32x32 skin piece at (64,64) is a 2-pixel frame around a
    // stretchable centre (RGSS2 expands only the inner part, not the border).
    // With pulseTick >= 0 the alpha follows the original 32-frame pulse.
    static int cursorAlpha(int pulseTick, int baseAlpha);
    void drawCursorRect(int x, int y, int w, int h, int alpha = 255, int pulseTick = -1);
    void drawCursorRow(int x, int y, int w, int h = 24, int pulseTick = -1);
    SDL_Texture *fileTexture(const std::string &path);
    void trimFileImages();
    void drawParallax(game::Game &g);
    void updateCharacterEase(game::Game &g);
    void easedPosition(game::Game &g, int key, int targetX, int targetY, int &x, int &y) const;
    void drawAnimations(game::Game &g);
    void drawTint(game::Game &g);
    void drawPictures(game::Game &g);
    void drawWeather(game::Game &g);
    void drawBalloon(int balloonId, int timer, int cx, int bottom, int height);
    void drawText(int x, int topY, const std::string &utf8, const SDL_Color &color,
                  int maxChars = -1);
    void drawTextScaled(int x, int topY, const std::string &utf8, const SDL_Color &color,
                        float scale, float ascent, std::map<int, Glyph> &glyphs,
                        int maxChars = -1);
    void drawTextFitted(int x, int topY, int maxWidth, const std::string &utf8,
                        const SDL_Color &color);
    int textWidthScaled(const std::string &utf8, float scale) const;
    // Cached rounded advance of one codepoint at a font scale.
    int glyphAdvance(int codepoint, float scale) const;
    SDL_Color textColor(int index);

    SDL_Renderer *sdl_ = nullptr;
    asset::Loader *assets_ = nullptr;
    std::map<std::string, SDL_Texture *> textures_;
    // Save-slot thumbnails, keyed by path. A null texture marks a missing or
    // bad file. Loaded textures are dropped least recently used first.
    struct FileImage {
        SDL_Texture *texture = nullptr;
        unsigned long long lastUsed = 0;
    };
    std::map<std::string, FileImage> fileImages_;
    unsigned long long fileImageUses_ = 0;
    unsigned fileImageGeneration_ = 0;
    std::map<std::string, bool> missing_;
    // Timing v8.6 slow-motion sprite easing (Sprite_Character @gg86_px/py).
    // Key 0 is the player, positive keys are map event IDs.
    struct EaseState {
        int px = 0, py = 0;
        bool has = false;
    };
    std::map<int, EaseState> ease_;
    unsigned easeGeneration_ = 0;
    int easeFrame_ = -1;
    SDL_Texture *sheets_[9] = {};
    bool sheetsReady_ = false;
    SDL_Texture *skin_ = nullptr;
    bool skinReady_ = false;

    // Decoded images are released as soon as a texture copies them. Character
    // sheets and pictures are the large ones, so the oldest of those are
    // dropped when the texture set grows past this budget. Some rooms show
    // many large sheets at once (the hidden instructions in the first room
    // need about 35 MB; the generator room on map 52 shows four huge
    // cutscene sheets that need about 70 MB; map 40, white latex ground,
    // needs about 140 MB with the barrier sheets, Puro and the fake trees).
    // Sheets drawn in the last kHotFrames frames are never evicted, so a
    // room that needs more than the budget keeps all of its sheets instead
    // of decoding and evicting them every frame (which made map 40 take
    // 700-2000 ms per frame). The budget itself limits the sheets that are
    // no longer in use: they are freed once they have been cold for
    // kHotFrames frames.
    static constexpr size_t kDynamicBytesLimit = 128u * 1024u * 1024u;
    static constexpr unsigned long long kHotFrames = 60;
    std::map<std::string, size_t> textureBytes_;
    std::map<std::string, unsigned long long> textureUsed_;
    std::map<std::string, unsigned long long> textureFrame_;
    unsigned long long textureTick_ = 0;
    unsigned long long frameSerial_ = 0;
    size_t dynamicBytes_ = 0;
    size_t textureBytesTotal_ = 0;
    unsigned long long textureLoads_ = 0;
    unsigned long long textureEvictions_ = 0;

    std::vector<uint8_t> fontData_;
    bool fontReady_ = false;
    float fontScale_ = 1.0f;
    float ascent_ = 12.0f;
    std::map<int, Glyph> glyphs_;
    float smallScale_ = 1.0f;      // 12 px fallback font for long menu lines
    float smallAscent_ = 9.0f;
    bool smallReady_ = false;
    std::map<int, Glyph> smallGlyphs_;
    mutable std::map<std::pair<int, int>, int> advanceCache_;   // (codepoint, scale) -> width
    float bigScale_ = 1.0f;
    float bigAscent_ = 0.0f;
    bool bigReady_ = false;
    void *fontInfo_ = nullptr;   // stbtt_fontinfo, allocated in render.cpp
};

} // namespace render
