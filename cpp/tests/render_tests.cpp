// Tests the save-slot thumbnail cache and prefetch policy without a display.
// Run with `make test` or `./build/render_tests`.
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include <SDL.h>

#include "app/save_prefetch.h"
#include "asset/asset.h"
#include "asset/png_write.h"
#include "game/game.h"
#include "render/render.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void check(bool okay, const std::string &what) {
    if (okay) return;
    std::cerr << "FAIL: " << what << "\n";
    ++g_failures;
}

fs::path makeTempDir() {
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    if (base.empty()) base = ".";
    std::random_device random;
    for (int attempt = 0; attempt < 100; ++attempt) {
        fs::path dir = base / ("whiteout-render-tests-" + std::to_string(random()) + "-" +
                               std::to_string(attempt));
        if (fs::create_directories(dir, ec) && !ec) return dir;
    }
    return fs::path();
}

std::string writeThumb(const fs::path &dir, int index) {
    asset::Image image;
    image.width = 8;
    image.height = 6;
    image.rgba.resize(8 * 6 * 4);
    for (size_t i = 0; i < image.rgba.size(); i += 4) {
        image.rgba[i] = static_cast<uint8_t>(index * 13 + i);
        image.rgba[i + 1] = static_cast<uint8_t>(index * 7 + i * 3);
        image.rgba[i + 2] = static_cast<uint8_t>(index * 5 + i * 5);
        image.rgba[i + 3] = 255;
    }
    std::string path = (dir / ("thumb" + std::to_string(index) + ".png")).string();
    std::string error;
    check(asset::writePng(path, image, error), "write thumbnail: " + error);
    return path;
}

void testSavePrefetch() {
    int before = g_failures;
    const int slots = 5, window = 2;
    save_prefetch::State state;
    std::vector<bool> cached(slots, false);
    // Models the client: a returned slot is decoded and cached at once.
    auto next = [&](int cursor, unsigned generation) {
        std::string path = state.next(cursor, slots, window, generation, [&](int slot) {
            return cached[slot] ? std::string() : "slot" + std::to_string(slot);
        });
        if (!path.empty()) cached[std::stoi(path.substr(4))] = true;
        return path;
    };

    // Cursor 1, scrolling up: 0 and 4 first (wrapping past slot 0), then 2, 3.
    check(next(1, 1) == "slot0", "prefetch: first older slot");
    check(next(1, 1) == "slot4", "prefetch: wraps around slot 0");
    check(next(1, 1) == "slot2", "prefetch: then the other direction");
    check(next(1, 1) == "slot3", "prefetch: other direction wraps");
    check(next(1, 1).empty(), "prefetch: ends when the window is loaded");
    int calls = 0;
    check(state.next(1, slots, window, 1, [&](int) {
              ++calls;
              return std::string("slot");
          }).empty() && calls == 0,
          "prefetch: settled window is not scanned again");

    // A cursor move changes the direction and starts a new scan.
    cached.assign(slots, false);
    state.cursorMoved(1);
    check(next(1, 1) == "slot2", "prefetch: follows a downward move");
    check(next(1, 1) == "slot3", "prefetch: second slot down");
    check(next(1, 1) == "slot0", "prefetch: then the other direction down");
    check(next(1, 1) == "slot4", "prefetch: last slot in the window");
    check(next(1, 1).empty(), "prefetch: window loaded again");

    // A cleared thumbnail cache rescans; a cursor refresh keeps the direction.
    cached.assign(slots, false);
    check(next(1, 2) == "slot2", "prefetch: cache generation change rescans");
    cached.assign(slots, true);
    cached[0] = false;
    check(next(1, 2) == "slot0", "prefetch: skips cached slots");
    check(next(1, 2).empty(), "prefetch: settles for the new generation");
    state.cursorMoved(0);
    cached.assign(slots, true);
    cached[4] = false;
    check(next(1, 2) == "slot4", "prefetch: cursor refresh keeps the direction");

    if (g_failures == before) std::cout << "ok   save prefetch\n";
}

} // namespace

int main() {
    fs::path dir = makeTempDir();
    if (dir.empty()) {
        std::cerr << "error: cannot create a temporary folder\n";
        return 2;
    }
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, 544, 416, 32, SDL_PIXELFORMAT_ABGR8888);
    check(surface != nullptr, std::string("create surface: ") + SDL_GetError());
    SDL_Renderer *sdl = surface ? SDL_CreateSoftwareRenderer(surface) : nullptr;
    check(sdl != nullptr, std::string("create software renderer: ") + SDL_GetError());

    if (sdl) {
        render::Renderer scene;
        scene.init(sdl, nullptr, dir.string());

        unsigned generation = scene.fileImageGeneration();
        std::string first = writeThumb(dir, 0);
        check(!scene.hasFileImage(first), "empty cache has no thumbnail");
        check(scene.fileImageCount() == 0, "empty cache holds no textures");
        scene.prefetchFileImage(first);
        check(scene.hasFileImage(first), "prefetch loads the thumbnail");
        check(scene.fileImageCount() == 1, "prefetch adds one texture");
        scene.prefetchFileImage(first);
        check(scene.fileImageCount() == 1, "prefetch of a cached thumbnail does nothing");

        std::string missing = (dir / "missing.png").string();
        scene.prefetchFileImage(missing);
        check(scene.hasFileImage(missing), "missing thumbnail is remembered as bad");
        check(scene.fileImageCount() == 1, "bad thumbnail adds no texture");

        scene.clearFileImages();
        check(!scene.hasFileImage(first) && !scene.hasFileImage(missing),
              "clearFileImages drops loaded and bad thumbnails");
        check(scene.fileImageCount() == 0, "clearFileImages frees all textures");
        check(scene.fileImageGeneration() != generation,
              "clearFileImages changes the thumbnail cache generation");
        generation = scene.fileImageGeneration();

        // The cache keeps only the most recently used thumbnails.
        const int total = static_cast<int>(render::Renderer::kFileImageCacheLimit) + 5;
        std::vector<std::string> paths;
        for (int i = 0; i < total; ++i) {
            paths.push_back(writeThumb(dir, i + 1));
            scene.prefetchFileImage(paths.back());
        }
        check(scene.fileImageCount() == render::Renderer::kFileImageCacheLimit,
              "cache is limited to kFileImageCacheLimit textures");
        check(!scene.hasFileImage(paths.front()), "oldest thumbnail is evicted");
        check(scene.hasFileImage(paths.back()), "newest thumbnail stays cached");

        // Using the oldest loaded thumbnail keeps it; the next oldest goes.
        const size_t firstLoaded = paths.size() - render::Renderer::kFileImageCacheLimit;
        const std::string reused = paths[firstLoaded];
        const std::string nextOldest = paths[firstLoaded + 1];
        check(scene.hasFileImage(reused), "least recently used thumbnail is still cached");
        scene.prefetchFileImage(reused);
        scene.prefetchFileImage(writeThumb(dir, total + 1));
        check(scene.hasFileImage(reused), "reused thumbnail stays cached");
        check(!scene.hasFileImage(nextOldest), "least recently used thumbnail is evicted");
        check(scene.fileImageCount() == render::Renderer::kFileImageCacheLimit,
              "cache stays at kFileImageCacheLimit after another load");

        // Game_Screen fade and Graphics.brightness combine on the screen.
        auto clearWhite = [&]() {
            SDL_SetRenderDrawColor(sdl, 255, 255, 255, 255);
            SDL_RenderClear(sdl);
        };
        auto pixelR = [&](int x, int y) {
            Uint8 rgba[4] = {0, 0, 0, 0};
            SDL_Rect one{x, y, 1, 1};
            SDL_RenderReadPixels(sdl, &one, SDL_PIXELFORMAT_ABGR8888, rgba, 4);
            return static_cast<int>(rgba[0]);
        };
        game::Game g;
        g.fade = 255.0;
        g.graphicsBrightness = 255.0;
        clearWhite();
        scene.drawScreen(g);
        check(pixelR(10, 10) == 255, "drawScreen: untinted frame stays at full brightness");
        g.fade = 0.0;
        clearWhite();
        scene.drawScreen(g);
        check(pixelR(10, 10) < 4, "drawScreen: Game_Screen black covers the frame");
        g.fade = 255.0;
        g.graphicsBrightness = 128.0;
        clearWhite();
        scene.drawScreen(g);
        int half = pixelR(10, 10);
        check(half >= 120 && half <= 136, "drawScreen: Graphics.brightness 128 dims the frame");
        g.fade = 128.0;
        g.graphicsBrightness = 128.0;
        clearWhite();
        scene.drawScreen(g);
        int quarter = pixelR(10, 10);
        check(quarter >= 56 && quarter <= 72,
              "drawScreen: fade and Graphics.brightness multiply");
        g.fade = 128.0;
        g.graphicsBrightness = 0.0;
        clearWhite();
        scene.drawScreen(g);
        check(pixelR(10, 10) < 4,
              "drawScreen: Graphics.brightness 0 covers the frame");

        // Save file preview without a snapshot bitmap: the hard shadow
        // rectangle (Save_.rb only calls contents.blur when a bitmap exists).
        SDL_SetRenderDrawColor(sdl, 255, 255, 255, 255);
        SDL_RenderClear(sdl);
        game::Game::SaveSlotInfo info;
        info.exists = true;
        scene.drawSaveScene(false, 0, 0, info, 0, 0, 0, 0);
        int h514 = pixelR(514, 300);
        int h516 = pixelR(516, 300);
        int h517 = pixelR(517, 300);
        int h518 = pixelR(518, 300);
        check(h514 == h516 && h516 < h517 && h517 == h518,
              "save shadow: missing snapshot keeps the hard shadow rectangle");

        // Save file preview with a snapshot bitmap: a 3x3 blurred shadow
        // halo (not a hard rectangle) extends past the snapshot.
        info.screenshot = first;
        SDL_SetRenderDrawColor(sdl, 255, 255, 255, 255);
        SDL_RenderClear(sdl);
        scene.drawSaveScene(false, 0, 0, info, 0, 0, 0, 0);
        int s514 = pixelR(514, 300);
        int s515 = pixelR(515, 300);
        int s516 = pixelR(516, 300);
        int s517 = pixelR(517, 300);
        int s518 = pixelR(518, 300);
        check(s514 == s515 && s514 < s516 && s516 < s517 && s517 < s518,
              "save shadow: right halo fades from opaque to the window background");
        int b516 = pixelR(516, 327);
        int b517 = pixelR(517, 328);
        int b518 = pixelR(518, 328);
        check(b516 < b517 && b517 < b518,
              "save shadow: bottom halo has blurred alpha bands");

        scene.shutdown();
        check(scene.fileImageGeneration() != generation,
              "shutdown changes the thumbnail cache generation");
    }
    if (sdl) SDL_DestroyRenderer(sdl);
    if (surface) SDL_FreeSurface(surface);
    std::error_code ec;
    fs::remove_all(dir, ec);
    testSavePrefetch();

    if (g_failures != 0) {
        std::cerr << "render tests: " << g_failures << " failed\n";
        return 1;
    }
    std::cout << "ok   thumbnail cache\n";
    std::cout << "render tests: all passed\n";
    return 0;
}
