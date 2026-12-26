#include "Canvas.h"
#include <algorithm>
#include <cstring>

namespace ui
{
    namespace
    {
        // Compact 5x7 font (ASCII 0x20..0x7E) stored as 5 column bytes (LSB = top row)
        const uint8_t kFont5x7[95][5] = {
            {0x00,0x00,0x00,0x00,0x00}, // ' '
            {0x00,0x00,0x5F,0x00,0x00}, // '!'
            {0x00,0x07,0x00,0x07,0x00}, // '"'
            {0x14,0x7F,0x14,0x7F,0x14}, // '#'
            {0x24,0x2A,0x7F,0x2A,0x12}, // '$'
            {0x23,0x13,0x08,0x64,0x62}, // '%'
            {0x36,0x49,0x55,0x22,0x50}, // '&'
            {0x00,0x05,0x03,0x00,0x00}, // '\''
            {0x00,0x1C,0x22,0x41,0x00}, // '('
            {0x00,0x41,0x22,0x1C,0x00}, // ')'
            {0x14,0x08,0x3E,0x08,0x14}, // '*'
            {0x08,0x08,0x3E,0x08,0x08}, // '+'
            {0x00,0x50,0x30,0x00,0x00}, // ','
            {0x08,0x08,0x08,0x08,0x08}, // '-'
            {0x00,0x60,0x60,0x00,0x00}, // '.'
            {0x20,0x10,0x08,0x04,0x02}, // '/'
            {0x3E,0x51,0x49,0x45,0x3E}, // '0'
            {0x00,0x42,0x7F,0x40,0x00}, // '1'
            {0x42,0x61,0x51,0x49,0x46}, // '2'
            {0x21,0x41,0x45,0x4B,0x31}, // '3'
            {0x18,0x14,0x12,0x7F,0x10}, // '4'
            {0x27,0x45,0x45,0x45,0x39}, // '5'
            {0x3C,0x4A,0x49,0x49,0x30}, // '6'
            {0x01,0x71,0x09,0x05,0x03}, // '7'
            {0x36,0x49,0x49,0x49,0x36}, // '8'
            {0x06,0x49,0x49,0x29,0x1E}, // '9'
            {0x00,0x36,0x36,0x00,0x00}, // ':'
            {0x00,0x56,0x36,0x00,0x00}, // ';'
            {0x08,0x14,0x22,0x41,0x00}, // '<'
            {0x14,0x14,0x14,0x14,0x14}, // '='
            {0x00,0x41,0x22,0x14,0x08}, // '>'
            {0x02,0x01,0x51,0x09,0x06}, // '?'
            {0x32,0x49,0x79,0x41,0x3E}, // '@'
            {0x7E,0x11,0x11,0x11,0x7E}, // 'A'
            {0x7F,0x49,0x49,0x49,0x36}, // 'B'
            {0x3E,0x41,0x41,0x41,0x22}, // 'C'
            {0x7F,0x41,0x41,0x22,0x1C}, // 'D'
            {0x7F,0x49,0x49,0x49,0x41}, // 'E'
            {0x7F,0x09,0x09,0x09,0x01}, // 'F'
            {0x3E,0x41,0x49,0x49,0x7A}, // 'G'
            {0x7F,0x08,0x08,0x08,0x7F}, // 'H'
            {0x00,0x41,0x7F,0x41,0x00}, // 'I'
            {0x20,0x40,0x41,0x3F,0x01}, // 'J'
            {0x7F,0x08,0x14,0x22,0x41}, // 'K'
            {0x7F,0x40,0x40,0x40,0x40}, // 'L'
            {0x7F,0x02,0x0C,0x02,0x7F}, // 'M'
            {0x7F,0x04,0x08,0x10,0x7F}, // 'N'
            {0x3E,0x41,0x41,0x41,0x3E}, // 'O'
            {0x7F,0x09,0x09,0x09,0x06}, // 'P'
            {0x3E,0x41,0x51,0x21,0x5E}, // 'Q'
            {0x7F,0x09,0x19,0x29,0x46}, // 'R'
            {0x46,0x49,0x49,0x49,0x31}, // 'S'
            {0x01,0x01,0x7F,0x01,0x01}, // 'T'
            {0x3F,0x40,0x40,0x40,0x3F}, // 'U'
            {0x1F,0x20,0x40,0x20,0x1F}, // 'V'
            {0x3F,0x40,0x38,0x40,0x3F}, // 'W'
            {0x63,0x14,0x08,0x14,0x63}, // 'X'
            {0x07,0x08,0x70,0x08,0x07}, // 'Y'
            {0x61,0x51,0x49,0x45,0x43}, // 'Z'
            {0x00,0x7F,0x41,0x41,0x00}, // '['
            {0x02,0x04,0x08,0x10,0x20}, // '\\'
            {0x00,0x41,0x41,0x7F,0x00}, // ']'
            {0x04,0x02,0x01,0x02,0x04}, // '^'
            {0x40,0x40,0x40,0x40,0x40}, // '_'
            {0x00,0x01,0x02,0x04,0x00}, // '`'
            {0x20,0x54,0x54,0x54,0x78}, // 'a'
            {0x7F,0x48,0x44,0x44,0x38}, // 'b'
            {0x38,0x44,0x44,0x44,0x20}, // 'c'
            {0x38,0x44,0x44,0x48,0x7F}, // 'd'
            {0x38,0x54,0x54,0x54,0x18}, // 'e'
            {0x08,0x7E,0x09,0x01,0x02}, // 'f'
            {0x0C,0x52,0x52,0x52,0x3E}, // 'g'
            {0x7F,0x08,0x04,0x04,0x78}, // 'h'
            {0x00,0x44,0x7D,0x40,0x00}, // 'i'
            {0x20,0x40,0x44,0x3D,0x00}, // 'j'
            {0x7F,0x10,0x28,0x44,0x00}, // 'k'
            {0x00,0x41,0x7F,0x40,0x00}, // 'l'
            {0x7C,0x04,0x18,0x04,0x78}, // 'm'
            {0x7C,0x08,0x04,0x04,0x78}, // 'n'
            {0x38,0x44,0x44,0x44,0x38}, // 'o'
            {0x7C,0x14,0x14,0x14,0x08}, // 'p'
            {0x08,0x14,0x14,0x18,0x7C}, // 'q'
            {0x7C,0x08,0x04,0x04,0x08}, // 'r'
            {0x48,0x54,0x54,0x54,0x20}, // 's'
            {0x04,0x3F,0x44,0x40,0x20}, // 't'
            {0x3C,0x40,0x40,0x20,0x7C}, // 'u'
            {0x1C,0x20,0x40,0x20,0x1C}, // 'v'
            {0x3C,0x40,0x30,0x40,0x3C}, // 'w'
            {0x44,0x28,0x10,0x28,0x44}, // 'x'
            {0x0C,0x50,0x50,0x50,0x3C}, // 'y'
            {0x44,0x64,0x54,0x4C,0x44}, // 'z'
            {0x00,0x08,0x36,0x41,0x00}, // '{'
            {0x00,0x00,0x7F,0x00,0x00}, // '|'
            {0x00,0x41,0x36,0x08,0x00}, // '}'
            {0x10,0x08,0x08,0x10,0x08}, // '~'
        };

        // Mario Kart DS 16-color Emblem palette
        const uint16_t kMkdsEmblemPal[16] = {
            0x0000,                  // 0 Transparent
            Rgb555(16, 16, 20),      // 1 Black
            Rgb555(248, 248, 248),   // 2 White
            Rgb555(140, 144, 152),   // 3 Gray
            Rgb555(136, 72, 32),     // 4 Brown
            Rgb555(232, 36, 36),     // 5 Red
            Rgb555(248, 136, 24),    // 6 Orange
            Rgb555(248, 192, 128),   // 7 Light Orange
            Rgb555(248, 224, 32),    // 8 Yellow
            Rgb555(96, 216, 64),     // 9 Light Green
            Rgb555(24, 128, 48),     // 10 Dark Green
            Rgb555(72, 184, 248),    // 11 Light Blue
            Rgb555(32, 72, 208),     // 12 Dark Blue
            Rgb555(144, 56, 208),    // 13 Purple
            Rgb555(168, 24, 64),     // 14 Crimson
            Rgb555(248, 128, 192),   // 15 Pink
        };
    }

    void Canvas::Clear(uint16_t color)
    {
        uint32_t pair = static_cast<uint32_t>(color) | (static_cast<uint32_t>(color) << 16);
        uint32_t* p = reinterpret_cast<uint32_t*>(_buf);
        for (int i = 0; i < (kScreenW * kScreenH) / 2; ++i)
            p[i] = pair;
    }

    void Canvas::PutPixel(int x, int y, uint16_t color)
    {
        if (x >= 0 && x < kScreenW && y >= 0 && y < kScreenH)
            _buf[y * kScreenW + x] = color;
    }

    void Canvas::FillRect(int x, int y, int w, int h, uint16_t color)
    {
        int x0 = std::max(0, x);
        int y0 = std::max(0, y);
        int x1 = std::min(kScreenW, x + w);
        int y1 = std::min(kScreenH, y + h);
        for (int py = y0; py < y1; ++py)
        {
            uint16_t* row = _buf + py * kScreenW;
            for (int px = x0; px < x1; ++px)
                row[px] = color;
        }
    }

    void Canvas::DrawHLine(int x, int y, int w, uint16_t color)
    {
        if (y < 0 || y >= kScreenH) return;
        int x0 = std::max(0, x);
        int x1 = std::min(kScreenW, x + w);
        uint16_t* row = _buf + y * kScreenW;
        for (int px = x0; px < x1; ++px)
            row[px] = color;
    }

    void Canvas::DrawVLine(int x, int y, int h, uint16_t color)
    {
        if (x < 0 || x >= kScreenW) return;
        int y0 = std::max(0, y);
        int y1 = std::min(kScreenH, y + h);
        for (int py = y0; py < y1; ++py)
            _buf[py * kScreenW + x] = color;
    }

    void Canvas::DrawRoundedFill(int x, int y, int w, int h, int radius, uint16_t fill)
    {
        if (w <= 0 || h <= 0) return;
        int r = std::min({radius, w / 2, h / 2});
        if (r <= 0)
        {
            FillRect(x, y, w, h, fill);
            return;
        }
        FillRect(x, y + r, w, h - 2 * r, fill);
        FillRect(x + r, y, w - 2 * r, r, fill);
        FillRect(x + r, y + h - r, w - 2 * r, r, fill);

        for (int dy = 0; dy < r; ++dy)
        {
            for (int dx = 0; dx < r; ++dx)
            {
                int ox = r - 1 - dx;
                int oy = r - 1 - dy;
                if (ox * ox + oy * oy <= r * r)
                {
                    PutPixel(x + dx, y + dy, fill);
                    PutPixel(x + w - 1 - dx, y + dy, fill);
                    PutPixel(x + dx, y + h - 1 - dy, fill);
                    PutPixel(x + w - 1 - dx, y + h - 1 - dy, fill);
                }
            }
        }
    }

    void Canvas::DrawRoundedRect(int x, int y, int w, int h, int radius, uint16_t fill, uint16_t border)
    {
        if (w <= 2 || h <= 2) return;
        DrawRoundedFill(x, y, w, h, radius, border);
        DrawRoundedFill(x + 1, y + 1, w - 2, h - 2, std::max(0, radius - 1), fill);
    }

    uint8_t Canvas::Utf8Next(const char*& p)
    {
        uint8_t c = static_cast<uint8_t>(*p++);
        if (c < 0x80) return c;
        // Decode common UTF-8 Latin-1 & symbol sequences to readable ASCII/symbols
        if ((c & 0xE0) == 0xC0 && *p)
        {
            uint8_t c2 = static_cast<uint8_t>(*p++);
            uint16_t cp = static_cast<uint16_t>(((c & 0x1F) << 6) | (c2 & 0x3F));
            switch (cp)
            {
                case 0x00C0: case 0x00C1: case 0x00C2: case 0x00C3: return 'A';
                case 0x00C7: return 'C';
                case 0x00C9: case 0x00CA: return 'E';
                case 0x00CD: return 'I';
                case 0x00D3: case 0x00D4: case 0x00D5: return 'O';
                case 0x00DA: return 'U';
                case 0x00E0: case 0x00E1: case 0x00E2: case 0x00E3: return 'a';
                case 0x00E7: return 'c';
                case 0x00E9: case 0x00EA: return 'e';
                case 0x00ED: return 'i';
                case 0x00F3: case 0x00F4: case 0x00F5: return 'o';
                case 0x00FA: return 'u';
                case 0x00B7: return '.';
                default: return '?';
            }
        }
        if ((c & 0xF0) == 0xE0 && p[0] && p[1])
        {
            uint8_t c2 = static_cast<uint8_t>(*p++);
            uint8_t c3 = static_cast<uint8_t>(*p++);
            uint16_t cp = static_cast<uint16_t>(((c & 0x0F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F));
            if (cp == 0x2605) return '*'; // star
            if (cp == 0x2014 || cp == 0x2013) return '-';
            if (cp == 0x2022) return '.';
            return ' ';
        }
        return ' ';
    }

    void Canvas::DrawGlyph(int x, int y, uint8_t ch, uint16_t color, int scale)
    {
        if (ch < 0x20 || ch > 0x7E) ch = '?';
        const uint8_t* cols = kFont5x7[ch - 0x20];
        for (int cx = 0; cx < 5; ++cx)
        {
            uint8_t bits = cols[cx];
            for (int cy = 0; cy < 7; ++cy)
            {
                if (bits & (1u << cy))
                {
                    if (scale == 1)
                        PutPixel(x + cx, y + cy, color);
                    else
                        FillRect(x + cx * scale, y + cy * scale, scale, scale, color);
                }
            }
        }
    }

    int Canvas::MeasureText(const char* text, int scale) const
    {
        if (!text) return 0;
        int chars = 0;
        const char* p = text;
        while (*p)
        {
            Utf8Next(p);
            chars++;
        }
        return chars > 0 ? (chars * 6 * scale - scale) : 0;
    }

    void Canvas::DrawText(int x, int y, const char* text, uint16_t color, int scale)
    {
        if (!text) return;
        int curX = x;
        const char* p = text;
        while (*p)
        {
            uint8_t ch = Utf8Next(p);
            DrawGlyph(curX, y, ch, color, scale);
            curX += 6 * scale;
        }
    }

    void Canvas::DrawTextClipped(int x, int y, int maxWidth, const char* text, uint16_t color, int scale)
    {
        if (!text || maxWidth <= 0) return;
        int step = 6 * scale;
        if (MeasureText(text, scale) <= maxWidth)
        {
            DrawText(x, y, text, color, scale);
            return;
        }
        int maxChars = std::max(0, (maxWidth - 3 * step) / step);
        int curX = x;
        const char* p = text;
        for (int i = 0; i < maxChars && *p; ++i)
        {
            uint8_t ch = Utf8Next(p);
            DrawGlyph(curX, y, ch, color, scale);
            curX += step;
        }
        DrawText(curX, y, "...", color, scale);
    }

    void Canvas::DrawTextCentered(int cx, int y, const char* text, uint16_t color, int scale)
    {
        int w = MeasureText(text, scale);
        DrawText(cx - w / 2, y, text, color, scale);
    }

    void Canvas::DrawTextRight(int rightX, int y, const char* text, uint16_t color, int scale)
    {
        int w = MeasureText(text, scale);
        DrawText(rightX - w, y, text, color, scale);
    }

    void Canvas::BlitSprite16(int x, int y, SpriteId id, const ThemePalette& theme)
    {
        const char* const* rows = GetSpriteRows(id);
        for (int sy = 0; sy < 16; ++sy)
        {
            const char* row = rows[sy];
            for (int sx = 0; sx < 16; ++sx)
            {
                uint16_t c = 0;
                switch (row[sx])
                {
                    case '.': continue;
                    case 'W': c = theme.text; break;
                    case 'S': c = theme.textMuted; break;
                    case 'D': c = theme.statusBar; break;
                    case 'K': c = theme.cardBorder; break;
                    case 'G': c = theme.gold; break;
                    case 'O': c = Rgb555(180, 128, 16); break;
                    case 'E': c = theme.emerald; break;
                    case 'R': c = theme.rose; break;
                    case 'B': c = theme.sky; break;
                    default:  continue;
                }
                PutPixel(x + sx, y + sy, c);
            }
        }
    }

    void Canvas::BlitNdsIcon32(int x, int y, const uint8_t* tiles512, const uint16_t* pal16)
    {
        if (!tiles512 || !pal16) return;
        int idx = 0;
        for (int tr = 0; tr < 4; ++tr)
        {
            for (int tc = 0; tc < 4; ++tc)
            {
                for (int ty = 0; ty < 8; ++ty)
                {
                    for (int tx = 0; tx < 8; tx += 2)
                    {
                        uint8_t b = tiles512[idx++];
                        uint8_t p0 = b & 0x0F;
                        uint8_t p1 = (b >> 4) & 0x0F;
                        int py = y + tr * 8 + ty;
                        int px = x + tc * 8 + tx;
                        if (p0 != 0) PutPixel(px, py, static_cast<uint16_t>(pal16[p0] | 0x8000u));
                        if (p1 != 0) PutPixel(px + 1, py, static_cast<uint16_t>(pal16[p1] | 0x8000u));
                    }
                }
            }
        }
    }

    void Canvas::BlitMkdsEmblem32(int x, int y, const uint8_t* emblem512)
    {
        if (!emblem512) return;
        for (int py = 0; py < 32; ++py)
        {
            for (int px = 0; px < 32; ++px)
            {
                int off = py * 32 + px;
                uint8_t b = emblem512[off >> 1];
                uint8_t idx = (off & 1) ? ((b >> 4) & 0x0F) : (b & 0x0F);
                if (idx != 0)
                    PutPixel(x + px, y + py, kMkdsEmblemPal[idx]);
            }
        }
    }

    void Canvas::DrawBattery(int x, int y, int bars, bool charging, const ThemePalette& theme)
    {
        uint16_t outline = charging ? theme.emerald : (bars <= 1 ? theme.rose : theme.textMuted);
        uint16_t fill = charging ? theme.emerald : (bars <= 1 ? theme.rose : theme.text);
        DrawHLine(x, y, 14, outline);
        DrawHLine(x, y + 7, 14, outline);
        DrawVLine(x, y, 8, outline);
        DrawVLine(x + 13, y, 8, outline);
        FillRect(x + 14, y + 2, 2, 4, outline);
        for (int i = 0; i < 4; ++i)
        {
            if (i < bars)
                FillRect(x + 2 + i * 3, y + 2, 2, 4, fill);
        }
    }
}
