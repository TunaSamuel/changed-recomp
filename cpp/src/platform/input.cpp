#include "input.h"

#include <cstdio>
#include <cstdlib>

namespace platform {
namespace {

const int kAxisDeadzone = 12000;

bool key(const Uint8 *keys, SDL_Scancode code) { return keys[code] != 0; }

} // namespace

Input::~Input() { shutdown(); }

void allowSteamVirtualGamepad() {
    // SDL 2.30.9 and newer ignore the virtual gamepad from Steam Input unless
    // Steam started the program, which hides the Steam Deck controls in
    // Desktop Mode. The hint has the same name as the environment variable,
    // so a value set by the player or by Steam stays in effect. SDL_GetHint
    // reads the environment too, including changes made with SDL_setenv on
    // Windows (the C library's getenv caches its own copy). An empty value
    // counts as no value, and would hide a normal-priority hint, so the
    // default uses override priority.
    const char *value = SDL_GetHint(kSteamVirtualGamepadHint);
    if (value && *value) return;
    SDL_SetHintWithPriority(kSteamVirtualGamepadHint, "1", SDL_HINT_OVERRIDE);
}

bool Input::init(std::string &error) {
    resetBindings();
    allowSteamVirtualGamepad();
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
        error = std::string("controller subsystem: ") + SDL_GetError();
        return false;
    }
    int count = SDL_NumJoysticks();
    for (int i = 0; i < count; ++i) openController(i);
    return true;
}

void Input::shutdown() {
    for (auto &pad : pads_) {
        if (pad) SDL_GameControllerClose(pad);
        pad = nullptr;
    }
    controllers_ = 0;
}

void Input::resetBindings() {
    static const SDL_Scancode defaults[static_cast<int>(Action::Count)] = {
        SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
        SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_LCTRL,
        SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_Q, SDL_SCANCODE_W,
        SDL_SCANCODE_F5, SDL_SCANCODE_F12, SDL_SCANCODE_F3, SDL_SCANCODE_F1, SDL_SCANCODE_F8
    };
    for (int i = 0; i < static_cast<int>(Action::Count); ++i) bindings_[i] = defaults[i];
}

bool Input::remappable(Action action) {
    int i = static_cast<int>(action);
    return i >= static_cast<int>(Action::Up) && i <= static_cast<int>(Action::ButtonR) &&
           action != Action::Ctrl;
}

bool Input::setBinding(Action action, SDL_Scancode scancode) {
    // System keys (F1 settings, F3 debug, F5/F11 fullscreen, F8 report,
    // F12 screenshot) keep their fixed function and cannot be bound.
    if (!remappable(action) || scancode == SDL_SCANCODE_UNKNOWN || scancode == SDL_SCANCODE_F1 ||
        scancode == SDL_SCANCODE_F3 || scancode == SDL_SCANCODE_F5 || scancode == SDL_SCANCODE_F11 ||
        scancode == SDL_SCANCODE_F12 || scancode == SDL_SCANCODE_F8)
        return false;
    bindings_[static_cast<int>(action)] = scancode;
    return true;
}

SDL_Scancode Input::binding(Action action) const {
    return bindings_[static_cast<int>(action)];
}

const char *Input::actionLabel(Action action) {
    switch (action) {
    case Action::Up: return "Move Up";
    case Action::Down: return "Move Down";
    case Action::Left: return "Move Left";
    case Action::Right: return "Move Right";
    case Action::Shift: return "Button A (Dash)";
    case Action::Cancel: return "Button B (Cancel)";
    case Action::Ok: return "Button C (Action)";
    case Action::ButtonX: return "Button X";
    case Action::ButtonY: return "Button Y";
    case Action::ButtonZ: return "Button Z";
    case Action::ButtonL: return "Button L";
    case Action::ButtonR: return "Button R";
    default: return "";
    }
}

void Input::openController(int deviceIndex) {
    if (controllers_ >= 4 || !SDL_IsGameController(deviceIndex)) return;
    SDL_GameController *pad = SDL_GameControllerOpen(deviceIndex);
    if (!pad) return;
    for (auto &slot : pads_) {
        if (!slot) {
            slot = pad;
            ++controllers_;
            const char *name = SDL_GameControllerName(pad);
            std::printf("controller %d: %s\n", controllers_, name ? name : "controller");
            return;
        }
    }
    SDL_GameControllerClose(pad);
}

void Input::closeController(SDL_JoystickID instanceId) {
    for (auto &slot : pads_) {
        if (!slot) continue;
        SDL_Joystick *joy = SDL_GameControllerGetJoystick(slot);
        if (joy && SDL_JoystickInstanceID(joy) == instanceId) {
            SDL_GameControllerClose(slot);
            slot = nullptr;
            if (controllers_ > 0) --controllers_;
            std::printf("controller removed\n");
            return;
        }
    }
}

void Input::handleEvent(const SDL_Event &event) {
    switch (event.type) {
    case SDL_QUIT:
        quitRequested_ = true;
        break;
    case SDL_CONTROLLERDEVICEADDED:
        openController(event.cdevice.which);
        break;
    case SDL_CONTROLLERDEVICEREMOVED:
        closeController(event.cdevice.which);
        break;
    default:
        break;
    }
}

void Input::newFrame() {
    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
    bool next[static_cast<int>(Action::Count)] = {};
    auto idx = [](Action a) { return static_cast<int>(a); };
    auto bound = [&](Action a) { return key(keys, bindings_[idx(a)]); };
    // A fixed alternate key (Enter, Space, numpad arrows, PgUp/PgDn) only
    // applies when no action is bound to it, so binding a button to Enter does
    // not also fire Action.
    auto taken = [&](SDL_Scancode sc) {
        for (int i = 0; i < static_cast<int>(Action::Count); ++i)
            if (remappable(static_cast<Action>(i)) && bindings_[i] == sc) return true;
        return false;
    };
    auto extraKey = [&](SDL_Scancode sc) { return !taken(sc) && key(keys, sc); };

    // Arrow keys (and the numeric keypad arrows, like Input.dir4).
    next[idx(Action::Up)] = bound(Action::Up) || extraKey(SDL_SCANCODE_KP_8);
    next[idx(Action::Down)] = bound(Action::Down) || extraKey(SDL_SCANCODE_KP_2);
    next[idx(Action::Left)] = bound(Action::Left) || extraKey(SDL_SCANCODE_KP_4);
    next[idx(Action::Right)] = bound(Action::Right) || extraKey(SDL_SCANCODE_KP_6);

    // RPG Maker VX button C (action): Space, Enter and the binding (Z default).
    next[idx(Action::Ok)] = bound(Action::Ok) || extraKey(SDL_SCANCODE_SPACE) ||
                            extraKey(SDL_SCANCODE_RETURN) || extraKey(SDL_SCANCODE_KP_ENTER);
    // Button B (cancel): Esc, Num 0 and the binding (X default).
    next[idx(Action::Cancel)] = bound(Action::Cancel) || extraKey(SDL_SCANCODE_ESCAPE) ||
                                extraKey(SDL_SCANCODE_KP_0);
    // Button A (dash): both Shift keys while the default LShift is unchanged.
    next[idx(Action::Shift)] = bound(Action::Shift) ||
                               (bindings_[idx(Action::Shift)] == SDL_SCANCODE_LSHIFT &&
                                extraKey(SDL_SCANCODE_RSHIFT));
    // Ctrl is the fixed skip key (FAST::BUT = Input::CTRL in Skip_.rb).
    next[idx(Action::Ctrl)] = key(keys, SDL_SCANCODE_LCTRL) || key(keys, SDL_SCANCODE_RCTRL);
    // Extra VX buttons used by the special-edition controls. L and R keep the
    // VX PageUp/PageDown alternates while their defaults (Q/W) are unchanged.
    next[idx(Action::ButtonX)] = bound(Action::ButtonX);
    next[idx(Action::ButtonY)] = bound(Action::ButtonY);
    next[idx(Action::ButtonZ)] = bound(Action::ButtonZ);
    next[idx(Action::ButtonL)] = bound(Action::ButtonL) ||
                                 (bindings_[idx(Action::ButtonL)] == SDL_SCANCODE_Q &&
                                  extraKey(SDL_SCANCODE_PAGEUP));
    next[idx(Action::ButtonR)] = bound(Action::ButtonR) ||
                                 (bindings_[idx(Action::ButtonR)] == SDL_SCANCODE_W &&
                                  extraKey(SDL_SCANCODE_PAGEDOWN));

    // Fixed system keys.
    next[idx(Action::Fullscreen)] = key(keys, SDL_SCANCODE_F5) || key(keys, SDL_SCANCODE_F11);
    next[idx(Action::Screenshot)] = key(keys, SDL_SCANCODE_F12);
    next[idx(Action::Debug)] = key(keys, SDL_SCANCODE_F3);
    next[idx(Action::Settings)] = key(keys, SDL_SCANCODE_F1);
    next[idx(Action::Report)] = key(keys, SDL_SCANCODE_F8);

    for (SDL_GameController *pad : pads_) {
        if (!pad) continue;
        auto button = [&](SDL_GameControllerButton b) {
            return SDL_GameControllerGetButton(pad, b) != 0;
        };
        static const SDL_GameControllerButton dpad[4] = {
            SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
            SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT};
        static const Action directions[4] = {Action::Up, Action::Down, Action::Left, Action::Right};
        for (int i = 0; i < 4; ++i)
            next[idx(directions[i])] = next[idx(directions[i])] || button(dpad[i]);

        Sint16 ax = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
        Sint16 ay = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        if (ay < -kAxisDeadzone) next[idx(Action::Up)] = true;
        if (ay > kAxisDeadzone) next[idx(Action::Down)] = true;
        if (ax < -kAxisDeadzone) next[idx(Action::Left)] = true;
        if (ax > kAxisDeadzone) next[idx(Action::Right)] = true;

        if (button(SDL_CONTROLLER_BUTTON_A)) next[idx(Action::Ok)] = true;
        if (button(SDL_CONTROLLER_BUTTON_B)) next[idx(Action::Cancel)] = true;
        if (button(SDL_CONTROLLER_BUTTON_Y)) next[idx(Action::Shift)] = true;
        if (button(SDL_CONTROLLER_BUTTON_X)) next[idx(Action::Ctrl)] = true;

        // System actions and the extra VX buttons used by the special-edition
        // controls. The triggers are analog, so use the same deadzone as the
        // left stick for their held state.
        if (button(SDL_CONTROLLER_BUTTON_START)) next[idx(Action::Settings)] = true;
        if (button(SDL_CONTROLLER_BUTTON_BACK)) next[idx(Action::Screenshot)] = true;
        if (button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) next[idx(Action::ButtonX)] = true;
        if (button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) next[idx(Action::ButtonY)] = true;
        if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > kAxisDeadzone)
            next[idx(Action::ButtonL)] = true;
        if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > kAxisDeadzone)
            next[idx(Action::ButtonR)] = true;
    }

    for (int i = 0; i < static_cast<int>(Action::Count); ++i) {
        pressed_[i] = next[i] && !previous_[i];
        previous_[i] = next[i];
        held_[i] = next[i];
    }
}

bool Input::down(Action action) const { return held_[static_cast<int>(action)]; }
bool Input::pressed(Action action) const { return pressed_[static_cast<int>(action)]; }

} // namespace platform
