#pragma once
#include "Manifest.h"
#include <cstdint>
#include <string>
#include <vector>

namespace net
{
    struct TransferProgress
    {
        volatile uint64_t downloaded = 0;
        volatile uint64_t total = 0;
        volatile uint32_t speedBps = 0;
        volatile bool cancelRequested = false;
        char phase[64] = {};

        void SetPhase(const char* text)
        {
            if (!text) { phase[0] = '\0'; return; }
            size_t i = 0;
            for (; i < sizeof(phase) - 1 && text[i]; ++i) phase[i] = text[i];
            phase[i] = '\0';
        }
    };

    class OtaUpdater
    {
    public:
        static void GlobalInit();
        static void GlobalCleanup();

        static bool FetchManifest(std::vector<UpdatePackage>& pkgs,
                                  TransferProgress& prog,
                                  std::string& outError);

        static bool DownloadAndInstall(UpdatePackage& pkg,
                                       TransferProgress& prog,
                                       std::string& outError);
    };
}
