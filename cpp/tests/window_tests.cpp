// Tests the first-run window size and mode rule without a display. Run with
// `make test` or `./build/window_tests`.
#include <iostream>
#include <string>
#include <utility>

#include "platform/window.h"

namespace {

int g_failures = 0;

void check(bool okay, const std::string &what) {
    if (okay) return;
    std::cerr << "FAIL: " << what << "\n";
    ++g_failures;
}

std::string label(const platform::WindowStart &start) {
    return std::string(start.fullscreen ? "fullscreen" : "windowed") + " " +
           std::to_string(start.scale) + "x";
}

} // namespace

int main() {
    platform::WindowConfig firstRun;
    firstRun.autoFullscreen = true;   // as main() sets it with no saved or command-line choice

    const std::pair<int, int> small[] = {{1280, 800}, {1366, 768}, {1024, 768}};
    for (const auto &size : small) {
        auto start = platform::chooseWindowStart(firstRun, size.first, size.second);
        check(start.fullscreen && start.scale == 1,
              "auto: " + std::to_string(size.first) + "x" + std::to_string(size.second) +
                  " starts fullscreen 1x, got " + label(start));
    }

    auto large = platform::chooseWindowStart(firstRun, 1920, 1040);
    check(!large.fullscreen && large.scale == 2, "auto: 1920x1040 stays windowed 2x, got " + label(large));
    auto exact = platform::chooseWindowStart(firstRun, 1088, 832);
    check(!exact.fullscreen && exact.scale == 2, "auto: 1088x832 stays windowed 2x, got " + label(exact));

    platform::WindowConfig gameMode = firstRun;
    gameMode.steamGameMode = true;
    auto deck1080 = platform::chooseWindowStart(gameMode, 1920, 1080);
    check(deck1080.fullscreen && deck1080.scale == 2,
          "game mode: 1920x1080 fills the screen, 2x window underneath, got " + label(deck1080));
    auto deck800 = platform::chooseWindowStart(gameMode, 1280, 800);
    check(deck800.fullscreen && deck800.scale == 1,
          "game mode: 1280x800 fills the screen, 1x window underneath, got " + label(deck800));

    platform::WindowConfig saved;
    saved.autoFullscreen = false;
    auto kept = platform::chooseWindowStart(saved, 1280, 800);
    check(!kept.fullscreen && kept.scale == 2, "saved windowed setting is kept, got " + label(kept));

    platform::WindowConfig forced;
    forced.fullscreen = true;
    auto forcedStart = platform::chooseWindowStart(forced, 1920, 1040);
    check(forcedStart.fullscreen && forcedStart.scale == 2,
          "explicit fullscreen keeps the 2x window underneath, got " + label(forcedStart));

    platform::WindowConfig fitDesktop;
    fitDesktop.scale = 0;
    auto fitSmall = platform::chooseWindowStart(fitDesktop, 1280, 800);
    check(!fitSmall.fullscreen && fitSmall.scale == 1,
          "--scale 0 on 1280x800 is windowed 1x, got " + label(fitSmall));
    auto fitLarge = platform::chooseWindowStart(fitDesktop, 1920, 1040);
    check(!fitLarge.fullscreen && fitLarge.scale == 2,
          "--scale 0 on 1920x1040 is windowed 2x, got " + label(fitLarge));

    auto unknown = platform::chooseWindowStart(firstRun, 0, 0);
    check(!unknown.fullscreen && unknown.scale == 2,
          "unknown display stays windowed 2x, got " + label(unknown));

    if (g_failures != 0) {
        std::cerr << "window tests: " << g_failures << " failed\n";
        return 1;
    }
    std::cout << "ok   window start mode\n";
    std::cout << "window tests: all passed\n";
    return 0;
}
