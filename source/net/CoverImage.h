#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace net
{
    constexpr int kPicoBmpWidth      = 128;
    constexpr int kPicoBmpVisibleW   = 106;
    constexpr int kPicoBmpHeight     = 96;
    constexpr int kPicoBmpFileSize   = 0x436 + kPicoBmpWidth * kPicoBmpHeight; // 13,366 bytes exact

    constexpr int kCoverThumbW       = 53;
    constexpr int kCoverThumbH       = 48;

    class CoverImage
    {
    public:
        // Decodes a baseline or progressive JPEG from memory, bilinearly scales to 106x96,
        // quantizes with optimal 255-color Median-Cut (+ index 0 = black padding),
        // and encodes an exact 13,366-byte bottom-up 8bpp 128x96 BMP for DS Y Launcher / Pico Launcher.
        // Optionally fills a 53x48 RGB555 preview buffer for live on-screen display.
        static bool JpegToPicoBmp(const uint8_t* jpegData, size_t jpegSize,
                                  std::vector<uint8_t>& outBmp,
                                  uint16_t* outPreview53x48 = nullptr,
                                  std::string* outError = nullptr);

        // Maps 4th character of NDS GameCode (region byte) to GameTDB region folder ("US", "EN", "JA", etc.)
        static const char* GameTdbRegionFromCode(char regionChar);

        // Returns true if 4-char gameCode is a valid retail NDS/DSi title ID (4 ASCII alphanumeric chars)
        static bool IsValidGameCode(const char* code4);
    };
}
