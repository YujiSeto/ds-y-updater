#pragma once
#include "Manifest.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace net
{
    struct SdEntry
    {
        std::string name;
        uint64_t size = 0;
        bool isDir = false;
    };

    class SdStorage
    {
    public:
        static void InitDrivePrefix();
        static const std::string& GetDrivePrefix();
        static std::string ResolvePath(const std::string& relPath);

        static bool DirExists(const std::string& path);
        static bool FileExists(const std::string& path, uint32_t* outSize = nullptr);
        static void EnsureDir(const std::string& dirPath);
        static void EnsureParentDirs(const std::string& fullFilePath);

        static bool IsProtectedPath(const std::string& cleanRelPath);
        static bool RemoveRecursive(const std::string& fullPath, int depth = 0);
        static std::vector<SdEntry> ListDirectory(const std::string& cleanRelDir);
        static bool GetFreeSpace(uint64_t& outFreeBytes, uint64_t& outTotalBytes);

        static bool LoadDarkThemeFromPicoConfig();
        static std::string LoadGamesFolderFromPicoConfig();
        static bool ReadOptionalWifiConfig(std::string& outSsid, std::string& outPass);
        static bool SaveWifiConfig(const std::string& ssid, const std::string& pass);
        static bool LoadNdsIcon(const std::string& fullNdsPath, uint8_t outTiles[512], uint16_t outPal[16]);

        static std::map<std::string, std::string> LoadInstalledVersions();
        static void SaveInstalledVersions(const std::map<std::string, std::string>& versions);
        static void SyncPackagesWithDisk(std::vector<UpdatePackage>& pkgs);
        static void RecordInstalledVersion(const std::string& id, const std::string& version);

        static bool ReplaceFileAtomic(const std::string& tmpPath, const std::string& destPath);
    };
}
