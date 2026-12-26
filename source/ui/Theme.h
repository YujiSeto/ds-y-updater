#pragma once
#include <cstdint>

namespace ui
{
    constexpr uint16_t Rgb555(uint8_t r, uint8_t g, uint8_t b)
    {
        return static_cast<uint16_t>(0x8000u | ((r >> 3) & 31u) | (((g >> 3) & 31u) << 5) | (((b >> 3) & 31u) << 10));
    }

    struct ThemePalette
    {
        uint16_t bg;
        uint16_t statusBar;
        uint16_t card;
        uint16_t cardSelected;
        uint16_t cardBorder;
        uint16_t cardBorderSelected;
        uint16_t pill;
        uint16_t text;
        uint16_t textMuted;
        uint16_t textSubtle;
        uint16_t accent;
        uint16_t accentText;
        uint16_t emerald;
        uint16_t gold;
        uint16_t rose;
        uint16_t sky;
    };

    inline constexpr ThemePalette kDarkTheme = {
        Rgb555(21, 23, 28),    // bg (#15171C)
        Rgb555(15, 17, 21),    // statusBar (#0F1115)
        Rgb555(32, 35, 43),    // card (#20232B)
        Rgb555(46, 51, 63),    // cardSelected (#2E333F)
        Rgb555(48, 52, 64),    // cardBorder
        Rgb555(184, 194, 212), // cardBorderSelected
        Rgb555(40, 44, 54),    // pill
        Rgb555(238, 240, 246), // text
        Rgb555(148, 156, 172), // textMuted
        Rgb555(104, 112, 128), // textSubtle
        Rgb555(222, 228, 240), // accent
        Rgb555(18, 20, 24),    // accentText
        Rgb555(74, 222, 128),  // emerald (#4ADE80)
        Rgb555(250, 204, 21),  // gold (#FACC15)
        Rgb555(235, 92, 110),  // rose (#EB5C6E)
        Rgb555(96, 165, 250),  // sky (#60A5FA)
    };

    inline constexpr ThemePalette kLightTheme = {
        Rgb555(242, 244, 248), // bg (#F2F4F8)
        Rgb555(230, 233, 240), // statusBar
        Rgb555(255, 255, 255), // card
        Rgb555(218, 224, 236), // cardSelected
        Rgb555(210, 215, 226), // cardBorder
        Rgb555(36, 42, 54),    // cardBorderSelected
        Rgb555(228, 232, 240), // pill
        Rgb555(22, 25, 32),    // text
        Rgb555(96, 104, 120),  // textMuted
        Rgb555(132, 140, 156), // textSubtle
        Rgb555(26, 30, 38),    // accent
        Rgb555(248, 250, 252), // accentText
        Rgb555(22, 163, 74),   // emerald (#16A34A)
        Rgb555(202, 138, 4),   // gold (#CA8A04)
        Rgb555(220, 38, 68),   // rose
        Rgb555(37, 99, 235),   // sky
    };
}
