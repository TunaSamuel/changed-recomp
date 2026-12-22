// SDL2 window and renderer with a 544x416 canvas fitted to the window.
#pragma once

#include <string>
#include <vector>

#include <SDL.h>

namespace platform {

constexpr int kCanvasWidth = 544;
constexpr int kCanvasHeight = 416;

struct WindowConfig {
    std::string title = "Changed";
    int scale = 2;          // window size factor, 0 = fit the desktop
    bool vsync = true;
    bool fullscreen = false;
    // Start fullscreen, at the display's own size, when the windowed size
    // does not fit the display. Used when no saved setting or command-line
    // option chooses the window mode or size.
    bool autoFullscreen = false;
    // Steam's Game Mode (a Steam Deck in Gaming Mode, or Big Picture): with
    // autoFullscreen, fill the screen at any display size.
    bool steamGameMode = false;
};

// Window size and mode for a display of a given size.
struct WindowStart {
    int scale = 2;
    bool fullscreen = false;
};

// Applies the WindowConfig rules for a display of displayW x displayH pixels.
// A width or height of 0 means the display size is unknown.
WindowStart chooseWindowStart(const WindowConfig &config, int displayW, int displayH);

class Window {
public:
    ~Window();

    // Creates the window and renderer. Returns false and fills `error` when
    // SDL2 cannot make one.
    bool init(const WindowConfig &config, std::string &error);

    SDL_Renderer *renderer() const { return renderer_; }

    // Current whole-number scale of the canvas. 1 or more.
    int scale() const { return scale_; }
    bool fullscreen() const { return fullscreen_; }
    // F1 -> Reduce Screen Flickering. True waits for the display refresh
    // (VSync) when a frame is shown. False when the renderer has no VSync
    // (for example the software fallback).
    bool vsync() const { return rendererVsync_; }

    // Changes VSync on the live renderer. Returns false when this SDL
    // renderer cannot do that; the caller then recreates the renderer.
    bool trySetVsync(bool on);
    // Replaces the renderer with one made for the given VSync setting. Every
    // texture made with the old renderer becomes invalid, so release them
    // before calling this.
    bool recreateRenderer(bool vsync, std::string &error);

    // Resizes the window to a whole-number scale (1..6) when windowed.
    // Other window sizes (for example maximised) fit the canvas keeping shape.
    bool setScale(int scale);
    // Returns false when SDL refuses the switch; the window stays as it was.
    bool setFullscreen(bool on);
    bool toggleFullscreen() { return setFullscreen(!fullscreen_); }

    // Starts drawing at the logical 544x416 size into a canvas texture.
    // endFrame scales that one texture to the window, so tiles and sprites do
    // not show seams when the camera scrolls at a fractional scale.
    void beginFrame();
    void endFrame();

    // Captures at the logical 544x416 size, with no letterbox and no scaling.
    // Call beginCapture after beginFrame, draw the scene, then call endCapture.
    bool beginCapture(std::string &error);
    bool endCapture(const std::string &path, std::string &error);
    // Reads the capture texture as RGBA8 (544x416) and returns to the window.
    bool endCapturePixels(std::vector<unsigned char> &rgba, int &width, int &height,
                          std::string &error);

private:
    void shutdown();
    void updateViewport();
    bool createRenderer(bool vsync, std::string &error);
    bool ensureCanvas(std::string &error);

    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    SDL_Texture *canvas_ = nullptr;
    SDL_Texture *capture_ = nullptr;
    SDL_Rect outputRect_{0, 0, kCanvasWidth, kCanvasHeight};
    int scale_ = 1;
    bool fullscreen_ = false;
    bool rendererVsync_ = false;
};

} // namespace platform
