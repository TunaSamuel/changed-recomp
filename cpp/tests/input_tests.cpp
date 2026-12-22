// Synthetic controller tests. They use SDL2's virtual joystick, so no real
// controller or display is needed. Run with `make test` or
// `./build/input_tests`.
#include <SDL.h>

#include <iostream>
#include <string>

#include "platform/input.h"

namespace {

int g_failures = 0;

void check(bool okay, const std::string &what) {
    if (okay) return;
    std::cerr << "FAIL: " << what << "\n";
    ++g_failures;
}

} // namespace

int main() {
#if !SDL_VERSION_ATLEAST(2, 0, 14)
    std::cout << "skipped: SDL2 virtual joystick needs 2.0.14 or newer\n";
    return 0;
#else
    SDL_SetMainReady();
    // Whiteout allows Steam Input's virtual gamepad, which SDL 2.30.9+ hides
    // from programs Steam did not start. An explicit value from the player's
    // environment keeps priority, and an empty value counts as unset.
    SDL_setenv(platform::kSteamVirtualGamepadHint, "0", 1);
    platform::allowSteamVirtualGamepad();
    check(!SDL_GetHintBoolean(platform::kSteamVirtualGamepadHint, SDL_TRUE),
          "controller: player environment value wins");
    SDL_setenv(platform::kSteamVirtualGamepadHint, "", 1);
    platform::allowSteamVirtualGamepad();
    check(SDL_GetHintBoolean(platform::kSteamVirtualGamepadHint, SDL_FALSE),
          "controller: empty environment value does not hide the virtual gamepad");
    SDL_setenv(platform::kSteamVirtualGamepadHint, "1", 1);
    if (SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        std::cerr << "error: cannot init controller subsystem: " << SDL_GetError() << "\n";
        return 2;
    }
    const int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
                                               SDL_CONTROLLER_AXIS_MAX,
                                               SDL_CONTROLLER_BUTTON_MAX, 0);
    if (index < 0) {
        std::cerr << "error: cannot attach virtual controller: " << SDL_GetError() << "\n";
        SDL_Quit();
        return 2;
    }
    SDL_Joystick *joy = SDL_JoystickOpen(index);
    if (!joy) {
        std::cerr << "error: cannot open virtual controller: " << SDL_GetError() << "\n";
        SDL_Quit();
        return 2;
    }

    platform::Input input;
    std::string error;
    check(input.init(error), "controller: start subsystem: " + error);
    check(input.controllerCount() == 1, "controller: virtual pad is detected");

    auto pump = [&]() {
        SDL_JoystickUpdate();
        SDL_GameControllerUpdate();
        SDL_PumpEvents();
        input.newFrame();
    };
    auto setButton = [&](SDL_GameControllerButton button, bool down) {
        SDL_JoystickSetVirtualButton(joy, button, down ? 1 : 0);
        pump();
    };
    auto checkButton = [&](SDL_GameControllerButton button, platform::Action action,
                           const char *name) {
        setButton(button, true);
        check(input.down(action), std::string("controller: ") + name + " down");
        check(input.pressed(action), std::string("controller: ") + name + " pressed");
        pump();
        check(input.down(action) && !input.pressed(action),
              std::string("controller: ") + name + " stays held");
        setButton(button, false);
        check(!input.down(action), std::string("controller: ") + name + " released");
    };

    checkButton(SDL_CONTROLLER_BUTTON_A, platform::Action::Ok, "A is Action");
    checkButton(SDL_CONTROLLER_BUTTON_B, platform::Action::Cancel, "B is Cancel");
    checkButton(SDL_CONTROLLER_BUTTON_Y, platform::Action::Shift, "Y is Dash");
    checkButton(SDL_CONTROLLER_BUTTON_X, platform::Action::Ctrl, "X is Skip");
    checkButton(SDL_CONTROLLER_BUTTON_LEFTSHOULDER, platform::Action::ButtonX, "LB is Button X");
    checkButton(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, platform::Action::ButtonY, "RB is Button Y");
    checkButton(SDL_CONTROLLER_BUTTON_START, platform::Action::Settings, "Start is Settings");
    checkButton(SDL_CONTROLLER_BUTTON_BACK, platform::Action::Screenshot, "Back is Screenshot");

    SDL_JoystickSetVirtualAxis(joy, SDL_CONTROLLER_AXIS_TRIGGERLEFT, 30000);
    pump();
    check(input.down(platform::Action::ButtonL), "controller: LT is Button L");
    SDL_JoystickSetVirtualAxis(joy, SDL_CONTROLLER_AXIS_TRIGGERLEFT, -32768);
    pump();
    check(!input.down(platform::Action::ButtonL), "controller: LT release clears Button L");

    SDL_JoystickSetVirtualAxis(joy, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 30000);
    pump();
    check(input.down(platform::Action::ButtonR), "controller: RT is Button R");
    SDL_JoystickSetVirtualAxis(joy, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, -32768);
    pump();
    check(!input.down(platform::Action::ButtonR), "controller: RT release clears Button R");

    SDL_JoystickClose(joy);
    SDL_Quit();
    if (g_failures != 0) {
        std::cerr << "input tests: " << g_failures << " failed\n";
        return 1;
    }
    std::cout << "ok   controller map\n";
    std::cout << "input tests: all passed\n";
    return 0;
#endif
}
