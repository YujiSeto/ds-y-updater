#pragma once
#include "CoverImage.h"
#include <cstdint>
#include <string>
#include <vector>

namespace net
{
    struct RomCoverItem
    {
        std::string fileName;
        std::string displayName;
        char gameCode[5] = {};
        bool hasCover = false;
    };

    struct CoverScanSummary
    {
        std::string folder = "/roms";
        int totalRoms = 0;
        int haveCovers = 0;
        int missingCovers = 0;
    };

    struct CoverScanProgress
    {
        volatile int scannedFiles = 0;
        volatile int retailFound = 0;
        volatile bool cancelRequested = false;
    };

    struct CoverProgress
    {
        volatile int current = 0;
        volatile int total = 0;
        volatile int downloaded = 0;
        volatile int notFound = 0;
        volatile bool cancelRequested = false;
        volatile bool hasPreview = false;
        char currentGame[48] = {};
        char currentCode[8] = {};
        uint16_t preview53x48[kCoverThumbW * kCoverThumbH] = {};

        void SetGame(const char* name, const char* code)
        {
            size_t i = 0;
            for (; i < sizeof(currentGame) - 1 && name && name[i]; ++i) currentGame[i] = name[i];
            currentGame[i] = '\0';
            size_t j = 0;
            for (; j < sizeof(currentCode) - 1 && code && code[j]; ++j) currentCode[j] = code[j];
            currentCode[j] = '\0';
        }
    };

    class CoverDownloader
    {
    public:
        static CoverScanSummary ScanRoms(std::vector<RomCoverItem>& outItems,
                                         CoverScanProgress* scanProg = nullptr);

        // Downloads missing (or all) DS box art from GameTDB using a single persistent HTTPS keep-alive handle,
        // converts to 128x96 8bpp BMP (13,366 bytes), and saves atomically to /_pico/covers/nds/<GAMECODE>.bmp.
        static bool DownloadCovers(std::vector<RomCoverItem>& items,
                                   bool redownloadAll,
                                   CoverProgress& prog,
                                   std::string& outError);
    };
}
