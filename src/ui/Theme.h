#pragma once
#include <windows.h>

namespace yeet::ui {
using Color = unsigned;
constexpr int regular = 0, medium = 1, captionFont = 2, title = 3, icon = 4, largeIcon = 5, windowIcon = 6;
inline constexpr wchar_t fontFamily[] = L"Segoe UI";
inline constexpr float fontSizes[] = {13.5f, 14, 12, 19, 16, 28, 9};

struct Palette {
    Color paper, sidebar, panel, stripe, line, ink, muted, accent, selection, field, hover, green, red;
};
constexpr Palette light = {0xffffff, 0xeef1f6, 0xf8f9fb, 0xf5f6f8, 0xe2e5eb, 0x1b1d22, 0x646974,
                           0x086bdc, 0xdceafc, 0xedf0f4, 0xe1e5ec, 0x159457, 0xc73a42};
constexpr Palette night = {0x202124, 0x27292e, 0x25262a, 0x292b30, 0x383a41, 0xf3f4f8, 0xb1b5bf,
                           0x65adff, 0x244369, 0x34363c, 0x404249, 0x49d48c, 0xff878b};
inline COLORREF rgb(Color c) {
    return RGB((c >> 16) & 255, (c >> 8) & 255, c & 255);
}
} // namespace yeet::ui
