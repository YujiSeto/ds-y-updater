#pragma once
#include "Manifest.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace net
{
    struct TransferProgress
    {
        uint64_t downloaded = 0;
        uint64_t total = 0;
        uint32_t speedBps = 0;
        std::string phase;
    };

    // Return false from callback to cancel the active HTTP transfer immediately!
    using ProgressCallback = std::function<bool(const TransferProgress&)>;

    class OtaUpdater
    {
    public:
        static void GlobalInit();
        static void GlobalCleanup();

        static bool FetchManifest(std::vector<UpdatePackage>& pkgs,
                                  ProgressCallback onProgress,
                                  std::string& outError);

        static bool DownloadAndInstall(UpdatePackage& pkg,
                                       ProgressCallback onProgress,
                                       std::string& outError);
    };
}
