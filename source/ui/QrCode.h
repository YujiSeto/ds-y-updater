#pragma once
#include <cstdint>
#include <cstring>

namespace ui
{
    // Pure C++17 ISO/IEC 18004 QR Code Generator (Version 2, 25x25 modules, ECC Level L).
    // Supports up to 32 ASCII/UTF-8 bytes (plenty for "http://192.168.100.250" or "http://dsy.local").
    class QrCodeV2
    {
    public:
        static constexpr int kSize = 25;
        static constexpr int kDataCodewords = 34;
        static constexpr int kEccCodewords  = 10;
        static constexpr int kTotalCodewords = kDataCodewords + kEccCodewords;

        bool Encode(const char* text)
        {
            if (!text) return false;
            size_t len = std::strlen(text);
            if (len == 0 || len > 32) return false;

            std::memset(_modules, 0, sizeof(_modules));
            std::memset(_isFunc, 0, sizeof(_isFunc));

            // 1. Encode Byte Mode bitstream into 34 data codewords
            uint8_t codewords[kTotalCodewords] = {};
            int bitPos = 0;
            auto appendBits = [&](uint32_t val, int bits) {
                for (int i = bits - 1; i >= 0; --i)
                {
                    if ((val >> i) & 1u)
                        codewords[bitPos >> 3] |= static_cast<uint8_t>(1u << (7 - (bitPos & 7)));
                    ++bitPos;
                }
            };

            appendBits(0x4u, 4);                        // Mode: Byte (0100)
            appendBits(static_cast<uint32_t>(len), 8);  // Character count (8 bits for V1-V9)
            for (size_t i = 0; i < len; ++i)
                appendBits(static_cast<uint8_t>(text[i]), 8);

            int maxDataBits = kDataCodewords * 8;
            int termBits = (maxDataBits - bitPos >= 4) ? 4 : (maxDataBits - bitPos);
            appendBits(0, termBits);
            while (bitPos & 7) appendBits(0, 1);

            int cwIdx = bitPos >> 3;
            uint8_t padByte = 0xEC;
            while (cwIdx < kDataCodewords)
            {
                codewords[cwIdx++] = padByte;
                padByte = (padByte == 0xEC) ? 0x11 : 0xEC;
            }

            // 2. Compute 10 Reed-Solomon ECC codewords over GF(256) (poly 0x11D)
            ComputeReedSolomon(codewords, kDataCodewords, codewords + kDataCodewords, kEccCodewords);

            // 3. Draw function patterns (finders, separators, timing, alignment, dark module, format reserve)
            PlaceFunctionPatterns();

            // 4. Place all 44 codewords (352 bits) in standard zig-zag order
            PlaceDataBits(codewords, kTotalCodewords);

            // 5. Evaluate masks 0..7 and select lowest penalty mask
            int bestMask = 0;
            int bestPenalty = 0x7FFFFFFF;
            for (int mask = 0; mask < 8; ++mask)
            {
                ApplyMask(mask);
                WriteFormatBits(mask);
                int pen = CalcPenalty();
                if (pen < bestPenalty)
                {
                    bestPenalty = pen;
                    bestMask = mask;
                }
                ApplyMask(mask); // XOR toggles back
            }

            ApplyMask(bestMask);
            WriteFormatBits(bestMask);
            _valid = true;
            return true;
        }

        bool IsValid() const { return _valid; }
        bool GetModule(int x, int y) const
        {
            if (x < 0 || x >= kSize || y < 0 || y >= kSize) return false;
            return _modules[y][x] != 0;
        }

    private:
        uint8_t _modules[kSize][kSize] = {};
        uint8_t _isFunc[kSize][kSize]  = {};
        bool _valid = false;

        static uint8_t GfMul(uint8_t a, uint8_t b)
        {
            uint8_t r = 0;
            for (int i = 0; i < 8; ++i)
            {
                if (b & 1u) r ^= a;
                bool hi = (a & 0x80u) != 0;
                a <<= 1;
                if (hi) a ^= 0x1Du; // x^8 + x^4 + x^3 + x^2 + 1 (0x11D)
                b >>= 1;
            }
            return r;
        }

        static void ComputeReedSolomon(const uint8_t* data, int dataLen, uint8_t* ecc, int eccLen)
        {
            // Generator polynomial for degree `eccLen`: prod_{i=0..eccLen-1} (x - alpha^i)
            uint8_t gen[16] = {};
            gen[eccLen - 1] = 1;
            uint8_t root = 1;
            for (int i = 0; i < eccLen; ++i)
            {
                for (int j = 0; j < eccLen; ++j)
                {
                    gen[j] = GfMul(gen[j], root);
                    if (j + 1 < eccLen) gen[j] ^= gen[j + 1];
                }
                root = GfMul(root, 2);
            }

            std::memset(ecc, 0, static_cast<size_t>(eccLen));
            for (int i = 0; i < dataLen; ++i)
            {
                uint8_t factor = data[i] ^ ecc[0];
                std::memmove(ecc, ecc + 1, static_cast<size_t>(eccLen - 1));
                ecc[eccLen - 1] = 0;
                for (int j = 0; j < eccLen; ++j)
                    ecc[j] ^= GfMul(gen[j], factor);
            }
        }

        void SetFunc(int x, int y, bool dark)
        {
            if (x < 0 || x >= kSize || y < 0 || y >= kSize) return;
            _modules[y][x] = dark ? 1 : 0;
            _isFunc[y][x] = 1;
        }

        void DrawFinder(int cx, int cy)
        {
            for (int dy = -4; dy <= 4; ++dy)
            {
                for (int dx = -4; dx <= 4; ++dx)
                {
                    int x = cx + dx;
                    int y = cy + dy;
                    if (x < 0 || x >= kSize || y < 0 || y >= kSize) continue;
                    int dist = (dx < 0 ? -dx : dx);
                    int distY = (dy < 0 ? -dy : dy);
                    if (distY > dist) dist = distY;
                    bool dark = (dist != 2 && dist != 4);
                    SetFunc(x, y, dark);
                }
            }
        }

        void PlaceFunctionPatterns()
        {
            // Timing patterns
            for (int i = 0; i < kSize; ++i)
            {
                SetFunc(6, i, (i & 1) == 0);
                SetFunc(i, 6, (i & 1) == 0);
            }

            // Three 7x7 finder patterns + white separators
            DrawFinder(3, 3);
            DrawFinder(kSize - 4, 3);
            DrawFinder(3, kSize - 4);

            // Version 2 single 5x5 alignment pattern centered at (18, 18)
            for (int dy = -2; dy <= 2; ++dy)
            {
                for (int dx = -2; dx <= 2; ++dx)
                {
                    int d = (dx < 0 ? -dx : dx);
                    int dY = (dy < 0 ? -dy : dy);
                    if (dY > d) d = dY;
                    SetFunc(18 + dx, 18 + dy, d != 1);
                }
            }

            // Reserve format info strips (filled later by WriteFormatBits)
            for (int i = 0; i <= 8; ++i)
            {
                if (i != 6)
                {
                    SetFunc(8, i, false);
                    SetFunc(i, 8, false);
                }
            }
            for (int i = 0; i < 8; ++i)
            {
                SetFunc(kSize - 1 - i, 8, false);
                SetFunc(8, kSize - 1 - i, false);
            }
            // Fixed dark module at (8, 4*version + 9) = (8, 17)
            SetFunc(8, kSize - 8, true);
        }

        void PlaceDataBits(const uint8_t* data, int byteCount)
        {
            int bitIdx = 0;
            int totalBits = byteCount * 8;
            for (int right = kSize - 1; right >= 1; right -= 2)
            {
                if (right == 6) right = 5; // skip vertical timing column
                for (int vert = 0; vert < kSize; ++vert)
                {
                    for (int j = 0; j < 2; ++j)
                    {
                        int x = right - j;
                        bool upward = ((right + 1) & 2) == 0;
                        int y = upward ? (kSize - 1 - vert) : vert;
                        if (!_isFunc[y][x] && bitIdx < totalBits)
                        {
                            bool bit = ((data[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1u) != 0;
                            _modules[y][x] = bit ? 1 : 0;
                            ++bitIdx;
                        }
                    }
                }
            }
        }

        static bool MaskPredicate(int mask, int x, int y)
        {
            switch (mask)
            {
                case 0: return ((x + y) % 2) == 0;
                case 1: return (y % 2) == 0;
                case 2: return (x % 3) == 0;
                case 3: return ((x + y) % 3) == 0;
                case 4: return (((y / 2) + (x / 3)) % 2) == 0;
                case 5: return ((x * y) % 2 + (x * y) % 3) == 0;
                case 6: return (((x * y) % 2 + (x * y) % 3) % 2) == 0;
                case 7: return (((x + y) % 2 + (x * y) % 3) % 2) == 0;
                default: return false;
            }
        }

        void ApplyMask(int mask)
        {
            for (int y = 0; y < kSize; ++y)
                for (int x = 0; x < kSize; ++x)
                    if (!_isFunc[y][x] && MaskPredicate(mask, x, y))
                        _modules[y][x] ^= 1;
        }

        void WriteFormatBits(int mask)
        {
            // Format bits for ECC Level L (01) + 3-bit mask: BCH(15,5) + XOR 0x5412
            static constexpr uint16_t kFormatL[8] = {
                0x77C4, 0x72F3, 0x7DAA, 0x789D,
                0x662F, 0x6318, 0x6C41, 0x6976
            };
            uint16_t bits = kFormatL[mask & 7];

            // First copy (around top-left finder)
            for (int i = 0; i <= 5; ++i)  _modules[i][8] = (bits >> i) & 1u;
            _modules[7][8] = (bits >> 6) & 1u;
            _modules[8][8] = (bits >> 7) & 1u;
            _modules[8][7] = (bits >> 8) & 1u;
            for (int i = 9; i < 15; ++i)  _modules[8][14 - i] = (bits >> i) & 1u;

            // Second copy (top-right and bottom-left)
            for (int i = 0; i < 8; ++i)   _modules[8][kSize - 1 - i] = (bits >> i) & 1u;
            for (int i = 8; i < 15; ++i)  _modules[kSize - 15 + i][8] = (bits >> i) & 1u;
            _modules[kSize - 8][8] = 1; // dark module
        }

        int CalcPenalty() const
        {
            int pen = 0;
            // Rule 1: runs of 5+ same-color modules in rows & cols
            for (int y = 0; y < kSize; ++y)
            {
                int run = 1;
                for (int x = 1; x < kSize; ++x)
                {
                    if (_modules[y][x] == _modules[y][x - 1]) { ++run; if (run == 5) pen += 3; else if (run > 5) pen += 1; }
                    else run = 1;
                }
            }
            for (int x = 0; x < kSize; ++x)
            {
                int run = 1;
                for (int y = 1; y < kSize; ++y)
                {
                    if (_modules[y][x] == _modules[y - 1][x]) { ++run; if (run == 5) pen += 3; else if (run > 5) pen += 1; }
                    else run = 1;
                }
            }
            // Rule 2: 2x2 same-color blocks
            for (int y = 0; y < kSize - 1; ++y)
                for (int x = 0; x < kSize - 1; ++x)
                    if (_modules[y][x] == _modules[y][x + 1] &&
                        _modules[y][x] == _modules[y + 1][x] &&
                        _modules[y][x] == _modules[y + 1][x + 1])
                        pen += 3;
            return pen;
        }
    };
}
