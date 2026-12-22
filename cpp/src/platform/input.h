// Keyboard and controller input, mapped to game actions.
#pragma once

#include <string>

#include <SDL.h>

namespace platform {

// Actions follow the RPG Maker VX buttons. Ok/Cancel/Shift are Input::C/B/A,
// Ctrl is the fixed skip key (Input::CTRL), and ButtonX/Y/Z/L/R are the extra
// VX buttons that Changed-special uses for its special-edition controls
// (default keys A, S, D, Q, W, like the RGSS2 player).
enum class Action {
    Up, Down, Left, Right,
    Ok, Cancel, Shift, Ctrl,
    ButtonX, ButtonY, ButtonZ, ButtonL, ButtonR,
    Fullscreen, Screenshot, Debug, Settings, Report,
    Count
};

// SDL hint (and environment variable) that lets SDL 2.30.9 and newer see
// Steam Input's virtual gamepad (Valve 28de:11ff). Those SDL versions hide it
// from programs that Steam did not start, as when the game is started from
// Desktop Mode on a Steam Deck.
constexpr const char *kSteamVirtualGamepadHint = "SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD";

// Sets kSteamVirtualGamepadHint unless the player's environment has a value.
// Call it before the controller subsystem starts.
void allowSteamVirtualGamepad();

class Input {
public:
    ~Input();

    // Opens every connected game controller. Returns false and fills `error`
    // only when the controller subsystem cannot start; the keyboard still works.
    bool init(std::string &error);

    // Call once for each SDL event.
    void handleEvent(const SDL_Event &event);

    // Call once per frame, before the fixed steps. Updates held and pressed.
    void newFrame();

    bool down(Action action) const;
    bool pressed(Action action) const;
    bool quitRequested() const { return quitRequested_; }
    int controllerCount() const { return controllers_; }

    // Keyboard bindings (the original F1 button configuration). The arrow keys
    // and the VX buttons A/B/C/X/Y/Z/L/R can be rebound; Ctrl and the F-keys
    // keep their fixed functions.
    void resetBindings();
    bool setBinding(Action action, SDL_Scancode key);
    SDL_Scancode binding(Action action) const;
    static bool remappable(Action action);
    static const char *actionLabel(Action action);

private:
    void shutdown();
    void openController(int deviceIndex);
    void closeController(SDL_JoystickID instanceId);

    bool held_[static_cast<int>(Action::Count)] = {};
    bool previous_[static_cast<int>(Action::Count)] = {};
    bool pressed_[static_cast<int>(Action::Count)] = {};
    // Defaults match RPG Maker VX: arrows move, C = Z, B = X, A = Shift,
    // X/Y/Z/L/R = A/S/D/Q/W. WASD and Q are not movement keys, so they stay
    // free for the game's special-edition controls. A controller uses
    // A/B/X/Y for C/B/Ctrl/Shift, Start for settings, Back for screenshots,
    // LB/RB for extra buttons X/Y, and LT/RT for extra buttons L/R.
    SDL_Scancode bindings_[static_cast<int>(Action::Count)] = {
        SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
        SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_LCTRL,
        SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_Q, SDL_SCANCODE_W,
        SDL_SCANCODE_F5, SDL_SCANCODE_F12, SDL_SCANCODE_F3, SDL_SCANCODE_F1, SDL_SCANCODE_F8
    };
    bool quitRequested_ = false;
    int controllers_ = 0;
    SDL_GameController *pads_[4] = {nullptr, nullptr, nullptr, nullptr};
};

} // namespace platform
