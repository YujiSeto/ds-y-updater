#pragma once
#include <cstdint>
#include "Theme.h"
#include "Sprites.h"

namespace ui
{
    constexpr int kScreenW = 256;
    constexpr int kScreenH = 192;

    class Canvas
    {
    public:
        explicit Canvas(uint16_t* buffer) : _buf(buffer) {}

        uint16_t* Data() { return _buf; }
        const uint16_t* Data() const { return _buf; }

        void Clear(uint16_t color);
        void PutPixel(int x, int y, uint16_t color);
        void FillRect(int x, int y, int w, int h, uint16_t color);
        void DrawHLine(int x, int y, int w, uint16_t color);
        void DrawVLine(int x, int y, int h, uint16_t color);
        void DrawRoundedRect(int x, int y, int w, int h, int radius, uint16_t fill, uint16_t border);
        void DrawRoundedFill(int x, int y, int w, int h, int radius, uint16_t fill);

        // Crisp 6x8 bitmap font with Latin-1 (Portuguese accents) support
        int MeasureText(const char* text, int scale = 1) const;
        void DrawText(int x, int y, const char* text, uint16_t color, int scale = 1);
        void DrawTextClipped(int x, int y, int maxWidth, const char* text, uint16_t color, int scale = 1);
        void DrawTextCentered(int cx, int y, const char* text, uint16_t color, int scale = 1);
        void DrawTextRight(int rightX, int y, const char* text, uint16_t color, int scale = 1);

        // Sprites & Icons
        void BlitSprite16(int x, int y, SpriteId id, const ThemePalette& theme);
        void BlitNdsIcon32(int x, int y, const uint8_t* tiles512, const uint16_t* pal16);
        void BlitMkdsEmblem32(int x, int y, const uint8_t* emblem512);
        void DrawBattery(int x, int y, int bars, bool charging, const ThemePalette& theme);

    private:
        uint16_t* _buf;

        void DrawGlyph(int x, int y, uint8_t ch, uint16_t color, int scale);
        static uint8_t Utf8Next(const char*& p);
    };
}
