// Wrapping of displayed message text for the 544x416 message window.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace game {

// Window_Message text area: a 544 px window with 16 px padding on each side,
// or 400 px when a 96 px face and its 16 px gap take part of the width.
constexpr int kMessageTextWidth = 512;
constexpr int kMessageFaceTextWidth = 400;

struct MessageLine {
    std::string text;
    bool centered = false;
};

// Turns one formatted Show Text line (already translated and with message
// codes expanded) into visual lines that fit in `maxWidth` pixels. A newline
// starts a new line, and two or more leading spaces centre a line (as does
// `centerFromSource`). `measure` returns the pixel width of one UTF-8
// character; when it is empty or returns 0, GNU Unifont's 8 px narrow and
// 16 px wide glyphs are assumed. Latin words break at a space when possible;
// wide text breaks between characters. Spaces at a break are dropped.
std::vector<MessageLine> wrapMessageText(const std::string &formatted, bool centerFromSource,
                                         int maxWidth,
                                         const std::function<int(const std::string &)> &measure);

} // namespace game
