#include "window.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "asset/png_write.h"

namespace platform {
namespace {

void clearToBackground(SDL_Renderer *renderer) {
    // Fullscreen++ (the original Screen script) fills its back window with a
    // black brush; the bars around the 544x416 picture are pure black.
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
}

} // namespace

WindowStart chooseWindowStart(const WindowConfig &config, int displayW, int displayH) {
    WindowStart start;
    start.scale = config.scale;
    if (start.scale <= 0) {
        start.scale = 2;
        if (displayW > 0 && displayH > 0)
            start.scale = std::max(1, std::min(displayW / kCanvasWidth, displayH / kCanvasHeight));
    }
    start.fullscreen = config.fullscreen;
    const bool windowTooBig = kCanvasWidth * start.scale > displayW || kCanvasHeight * start.scale > displayH;
    // Small displays, such as a Steam Deck (1280x800 or the Steam Game
    // Resolution) or a 1366x768 laptop, cannot hold the default 2x window.
    // Fill the display at its own size instead of showing a window that is
    // cropped or rescaled by the compositor. In Steam's Game Mode the game
    // fills the screen at any size, for example a 1920x1080 Game Resolution.
    if (config.autoFullscreen && displayW > 0 && displayH > 0 &&
        (windowTooBig || config.steamGameMode)) {
        start.fullscreen = true;
        if (windowTooBig) start.scale = 1;   // the window size when fullscreen is off
    }
    return start;
}

Window::~Window() { shutdown(); }

bool Window::init(const WindowConfig &config, std::string &error) {
    // The controller subsystem starts later in Input::init, after that code
    // has set the hints SDL2 needs to see Steam Input's virtual gamepad.
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        error = std::string("SDL_Init failed: ") + SDL_GetError();
        return false;
    }

    int displayW = 0, displayH = 0;
    SDL_Rect usable{0, 0, 0, 0};
    if (SDL_GetDisplayUsableBounds(0, &usable) == 0 && usable.w > 0 && usable.h > 0) {
        displayW = usable.w;
        displayH = usable.h;
    } else {
        SDL_DisplayMode mode;
        if (SDL_GetCurrentDisplayMode(0, &mode) == 0) {
            displayW = mode.w;
            displayH = mode.h;
        }
    }
    const WindowStart start = chooseWindowStart(config, displayW, displayH);
    const int scale = start.scale;
    const bool fullscreen = start.fullscreen;

    Uint32 flags = SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE;
    if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    window_ = SDL_CreateWindow(config.title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               kCanvasWidth * scale, kCanvasHeight * scale, flags);
    if (!window_) {
        error = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
        return false;
    }
    fullscreen_ = fullscreen;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");

    if (!createRenderer(config.vsync, error)) return false;
    if (!ensureCanvas(error)) return false;
    return true;
}

bool Window::createRenderer(bool vsync, std::string &error) {
    Uint32 renderFlags = SDL_RENDERER_ACCELERATED;
    if (vsync) renderFlags |= SDL_RENDERER_PRESENTVSYNC;
    renderer_ = SDL_CreateRenderer(window_, -1, renderFlags);
    rendererVsync_ = vsync;
    if (!renderer_) {
        // Headless machines and some drivers have no accelerated renderer.
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
        rendererVsync_ = false;
    }
    if (!renderer_) {
        error = std::string("SDL_CreateRenderer failed: ") + SDL_GetError();
        return false;
    }
    updateViewport();
    return true;
}

bool Window::trySetVsync(bool on) {
    if (!renderer_ || on == rendererVsync_) return renderer_ != nullptr;
    if (SDL_RenderSetVSync(renderer_, on ? 1 : 0) != 0) return false;
    rendererVsync_ = on;
    return true;
}

bool Window::recreateRenderer(bool vsync, std::string &error) {
    if (!window_) {
        error = "no window";
        return false;
    }
    const bool oldVsync = rendererVsync_;
    if (canvas_) SDL_DestroyTexture(canvas_);
    canvas_ = nullptr;
    if (capture_) SDL_DestroyTexture(capture_);
    capture_ = nullptr;
    if (renderer_) SDL_DestroyRenderer(renderer_);
    renderer_ = nullptr;
    rendererVsync_ = false;
    std::string createError;
    if (!createRenderer(vsync, createError)) {
        // Put the old renderer back so the caller still has one.
        std::string restoreError;
        if (createRenderer(oldVsync, restoreError) && ensureCanvas(restoreError))
            error = createError + " (old renderer restored)";
        else
            error = createError;
        return false;
    }
    return ensureCanvas(error);
}

bool Window::ensureCanvas(std::string &error) {
    if (!renderer_) {
        error = "no renderer";
        return false;
    }
    if (canvas_) return true;
    canvas_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET,
                                kCanvasWidth, kCanvasHeight);
    if (!canvas_) {
        error = std::string("cannot make canvas texture: ") + SDL_GetError();
        return false;
    }
    SDL_SetTextureBlendMode(canvas_, SDL_BLENDMODE_NONE);
    return true;
}

void Window::shutdown() {
    if (canvas_) SDL_DestroyTexture(canvas_);
    canvas_ = nullptr;
    if (capture_) SDL_DestroyTexture(capture_);
    capture_ = nullptr;
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    renderer_ = nullptr;
    window_ = nullptr;
}

bool Window::setScale(int scale) {
    if (!window_ || fullscreen_) return false;
    scale = std::max(1, std::min(scale, 6));
    SDL_SetWindowSize(window_, kCanvasWidth * scale, kCanvasHeight * scale);
    updateViewport();
    return true;
}

bool Window::setFullscreen(bool on) {
    if (!window_) return false;
    if (on == fullscreen_) return true;
    if (SDL_SetWindowFullscreen(window_, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) return false;
    fullscreen_ = on;
    updateViewport();
    return true;
}

void Window::updateViewport() {
    if (!renderer_) return;
    int outW = 0, outH = 0;
    SDL_GetRendererOutputSize(renderer_, &outW, &outH);
    if (outW <= 0 || outH <= 0) return;

    // SDL_RenderSetViewport multiplies the rectangle by the current render
    // scale. Reset the scale first so the viewport below is in output pixels.
    SDL_RenderSetScale(renderer_, 1.0f, 1.0f);

    if (fullscreen_) {
        // Fill as much of the display as possible and keep the 544x416 shape.
        // A 16:9 screen gets black bars at the sides instead of a stretched
        // picture; a display of the same shape fills edge to edge.
        float sx = static_cast<float>(outW) / kCanvasWidth;
        float sy = static_cast<float>(outH) / kCanvasHeight;
        float fit = std::min(sx, sy);
        int vw = std::max(1, static_cast<int>(std::lround(kCanvasWidth * fit)));
        int vh = std::max(1, static_cast<int>(std::lround(kCanvasHeight * fit)));
        scale_ = std::max(1, std::min(outW / kCanvasWidth, outH / kCanvasHeight));
        outputRect_ = SDL_Rect{(outW - vw) / 2, (outH - vh) / 2, vw, vh};
        return;
    }

    if (outW < kCanvasWidth || outH < kCanvasHeight) {
        // A window smaller than the canvas cannot show it at a whole scale.
        // Show the top-left part at 1:1 instead of drawing outside the window.
        scale_ = 1;
        outputRect_ = SDL_Rect{0, 0, std::min(outW, kCanvasWidth), std::min(outH, kCanvasHeight)};
    } else {
        // Fill the window while keeping the 544x416 shape. Whole-number
        // window sizes (from setScale / F1) scale exactly by that number, and
        // a maximised or freely resized window uses the largest fit instead
        // of leaving an extra letterbox around a smaller whole-number scale.
        float fit = std::min(static_cast<float>(outW) / kCanvasWidth,
                             static_cast<float>(outH) / kCanvasHeight);
        int vw = std::max(1, static_cast<int>(std::lround(kCanvasWidth * fit)));
        int vh = std::max(1, static_cast<int>(std::lround(kCanvasHeight * fit)));
        scale_ = std::min(outW / kCanvasWidth, outH / kCanvasHeight);
        outputRect_ = SDL_Rect{(outW - vw) / 2, (outH - vh) / 2, vw, vh};
    }
}

void Window::beginFrame() {
    if (!renderer_) return;
    updateViewport();
    SDL_SetRenderTarget(renderer_, canvas_);
    SDL_RenderSetViewport(renderer_, nullptr);
    SDL_RenderSetScale(renderer_, 1.0f, 1.0f);
    clearToBackground(renderer_);
}

void Window::endFrame() {
    if (!renderer_) return;
    SDL_SetRenderTarget(renderer_, nullptr);
    SDL_RenderSetViewport(renderer_, nullptr);
    SDL_RenderSetScale(renderer_, 1.0f, 1.0f);
    clearToBackground(renderer_);
    if (canvas_) {
        SDL_RenderCopy(renderer_, canvas_, nullptr, &outputRect_);
    }
    SDL_RenderPresent(renderer_);
}

bool Window::beginCapture(std::string &error) {
    if (!renderer_) {
        error = "no renderer";
        return false;
    }
    if (!capture_) {
        capture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET,
                                     kCanvasWidth, kCanvasHeight);
        if (!capture_) {
            error = std::string("cannot make capture texture: ") + SDL_GetError();
            return false;
        }
        SDL_SetTextureBlendMode(capture_, SDL_BLENDMODE_NONE);
    }
    if (SDL_SetRenderTarget(renderer_, capture_) != 0) {
        error = std::string("SDL_SetRenderTarget failed: ") + SDL_GetError();
        return false;
    }
    SDL_RenderSetViewport(renderer_, nullptr);
    SDL_RenderSetScale(renderer_, 1.0f, 1.0f);
    clearToBackground(renderer_);
    return true;
}

bool Window::endCapturePixels(std::vector<unsigned char> &rgba, int &width, int &height,
                              std::string &error) {
    if (!renderer_ || !capture_) {
        error = "no capture";
        return false;
    }
    std::vector<uint8_t> argb(static_cast<size_t>(kCanvasWidth) * kCanvasHeight * 4);
    bool okay = SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, argb.data(),
                                     kCanvasWidth * 4) == 0;
    if (!okay) error = std::string("SDL_RenderReadPixels failed: ") + SDL_GetError();
    SDL_SetRenderTarget(renderer_, nullptr);
    updateViewport();
    if (!okay) return false;
    width = kCanvasWidth;
    height = kCanvasHeight;
    rgba.resize(argb.size());
    for (size_t i = 0; i < static_cast<size_t>(kCanvasWidth) * kCanvasHeight; ++i) {
        rgba[i * 4 + 0] = argb[i * 4 + 2];
        rgba[i * 4 + 1] = argb[i * 4 + 1];
        rgba[i * 4 + 2] = argb[i * 4 + 0];
        rgba[i * 4 + 3] = 255;
    }
    return true;
}

bool Window::endCapture(const std::string &path, std::string &error) {
    std::vector<unsigned char> rgba;
    int width = 0, height = 0;
    if (!endCapturePixels(rgba, width, height, error)) return false;
    asset::Image image;
    image.width = width;
    image.height = height;
    image.rgba = std::move(rgba);
    return asset::writePng(path, image, error);
}

} // namespace platform
