#include "SdStorage.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <nds.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace net
{
    namespace
    {
        std::string gDrivePrefix = "fat:";

        std::string Trim(const std::string& s)
        {
            size_t a = 0;
            while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
            size_t b = s.size();
            while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
            return s.substr(a, b - a);
        }

        bool CopyFileFallback(const std::string& src, const std::string& dst)
        {
            FILE* in = std::fopen(src.c_str(), "rb");
            if (!in) return false;
            FILE* out = std::fopen(dst.c_str(), "wb");
            if (!out) { std::fclose(in); return false; }

            static uint8_t buf[16384];
            bool ok = true;
            while (true)
            {
                size_t n = std::fread(buf, 1, sizeof(buf), in);
                if (n > 0)
                {
                    if (std::fwrite(buf, 1, n, out) != n) { ok = false; break; }
                }
                if (n < sizeof(buf))
                {
                    if (std::ferror(in)) ok = false;
                    break;
                }
            }
            std::fflush(out);
            std::fclose(in);
            std::fclose(out);
            return ok;
        }
    }

    bool SdStorage::DirExists(const std::string& path)
    {
        DIR* d = opendir(path.c_str());
        if (d) { closedir(d); return true; }
        return false;
    }

    bool SdStorage::FileExists(const std::string& path, uint32_t* outSize)
    {
        struct stat st{};
        if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode))
        {
            if (outSize) *outSize = static_cast<uint32_t>(st.st_size);
            return true;
        }
        return false;
    }

    void SdStorage::InitDrivePrefix()
    {
        // On DSi/3DS with DSpico, fatInitDefault() defaults CWD to sd:/ (internal SD).
        // Always prefer fat: (DSpico DLDI microSD) whenever it is mounted.
        if (DirExists("fat:/_pico") || DirExists("fat:/roms") || DirExists("fat:/"))
        {
            gDrivePrefix = "fat:";
            return;
        }
        if (DirExists("sd:/_pico") || DirExists("sd:/roms") || DirExists("sd:/"))
        {
            gDrivePrefix = "sd:";
            return;
        }
        gDrivePrefix = "";
    }

    const std::string& SdStorage::GetDrivePrefix()
    {
        return gDrivePrefix;
    }

    std::string SdStorage::ResolvePath(const std::string& relPath)
    {
        if (relPath.empty()) return gDrivePrefix + "/";
        if (relPath.find(':') != std::string::npos) return relPath;
        if (relPath[0] == '/') return gDrivePrefix + relPath;
        return gDrivePrefix + "/" + relPath;
    }

    void SdStorage::EnsureDir(const std::string& dirPath)
    {
        if (dirPath.empty() || DirExists(dirPath)) return;
        size_t start = 0;
        size_t colon = dirPath.find(':');
        if (colon != std::string::npos) start = colon + 1;
        if (start < dirPath.size() && dirPath[start] == '/') ++start;

        for (size_t i = start; i <= dirPath.size(); ++i)
        {
            if (i == dirPath.size() || dirPath[i] == '/')
            {
                std::string sub = dirPath.substr(0, i);
                if (!sub.empty() && !DirExists(sub))
                    mkdir(sub.c_str(), 0777);
            }
        }
    }

    void SdStorage::EnsureParentDirs(const std::string& fullFilePath)
    {
        size_t slash = fullFilePath.find_last_of('/');
        if (slash != std::string::npos && slash > 0)
        {
            EnsureDir(fullFilePath.substr(0, slash));
        }
    }

    bool SdStorage::LoadDarkThemeFromPicoConfig()
    {
        std::string cfgPath = ResolvePath("/_pico/config.json");
        FILE* f = std::fopen(cfgPath.c_str(), "rb");
        if (!f) return true; // default DS Dark
        char buf[1024];
        size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        buf[n] = '\0';
        std::string txt(buf, n);
        if (txt.find("\"light\"") != std::string::npos ||
            txt.find("\"Light\"") != std::string::npos ||
            txt.find("\"DS Light\"") != std::string::npos)
        {
            return false;
        }
        return true;
    }

    std::string SdStorage::LoadGamesFolderFromPicoConfig()
    {
        std::string cfgPath = ResolvePath("/_pico/config.json");
        FILE* f = std::fopen(cfgPath.c_str(), "rb");
        if (!f) return "/roms";
        char buf[1024];
        size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        buf[n] = '\0';
        std::string txt(buf, n);
        std::string folder;
        if (detail::ExtractJsonFieldStr(txt, "gamesFolder", folder) ||
            detail::ExtractJsonFieldStr(txt, "romsFolder", folder))
        {
            std::string clean;
            if (SanitizeRelPath(folder, clean)) return clean;
        }
        return "/roms";
    }

    bool SdStorage::ReadOptionalWifiConfig(std::string& outSsid, std::string& outPass)
    {
        outSsid.clear();
        outPass.clear();
        std::string path = ResolvePath("/_pico/wifi.txt");
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;

        char line[256];
        std::vector<std::string> lines;
        while (std::fgets(line, sizeof(line), f))
        {
            std::string s = Trim(line);
            if (!s.empty() && s[0] != '#')
                lines.push_back(s);
        }
        std::fclose(f);
        if (lines.empty()) return false;

        for (const auto& l : lines)
        {
            if (l.rfind("SSID=", 0) == 0 || l.rfind("ssid=", 0) == 0)
                outSsid = Trim(l.substr(5));
            else if (l.rfind("PASS=", 0) == 0 || l.rfind("pass=", 0) == 0)
                outPass = Trim(l.substr(5));
            else if (l.rfind("PASSWORD=", 0) == 0 || l.rfind("password=", 0) == 0)
                outPass = Trim(l.substr(9));
        }

        if (outSsid.empty())
        {
            outSsid = lines[0];
            if (lines.size() >= 2) outPass = lines[1];
        }
        return !outSsid.empty();
    }

    bool SdStorage::SaveWifiConfig(const std::string& ssid, const std::string& pass)
    {
        if (ssid.empty()) return false;
        std::string path = ResolvePath("/_pico/wifi.txt");
        EnsureParentDirs(path);
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return false;
        std::fprintf(f, "SSID=%s\nPASS=%s\n", ssid.c_str(), pass.c_str());
        std::fflush(f);
        std::fclose(f);
        return true;
    }

    bool SdStorage::LoadNdsIcon(const std::string& fullNdsPath, uint8_t outTiles[512], uint16_t outPal[16])
    {
        FILE* f = std::fopen(fullNdsPath.c_str(), "rb");
        if (!f) return false;
        uint8_t offBuf[4] = {};
        bool ok = false;
        if (std::fseek(f, 0x68, SEEK_SET) == 0 && std::fread(offBuf, 1, 4, f) == 4)
        {
            uint32_t bannerOff = static_cast<uint32_t>(offBuf[0]) |
                                 (static_cast<uint32_t>(offBuf[1]) << 8) |
                                 (static_cast<uint32_t>(offBuf[2]) << 16) |
                                 (static_cast<uint32_t>(offBuf[3]) << 24);
            if (bannerOff >= 0x200)
            {
                if (std::fseek(f, static_cast<long>(bannerOff + 0x20), SEEK_SET) == 0 &&
                    std::fread(outTiles, 1, 512, f) == 512 &&
                    std::fread(outPal, 1, 32, f) == 32)
                {
                    ok = true;
                }
            }
        }
        std::fclose(f);
        return ok;
    }

    std::map<std::string, std::string> SdStorage::LoadInstalledVersions()
    {
        std::map<std::string, std::string> map;
        std::string path = ResolvePath("/_pico/updater_versions.ini");
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return map;
        char line[128];
        while (std::fgets(line, sizeof(line), f))
        {
            std::string s = Trim(line);
            size_t eq = s.find('=');
            if (eq != std::string::npos && eq > 0)
            {
                std::string k = Trim(s.substr(0, eq));
                std::string v = Trim(s.substr(eq + 1));
                if (!k.empty() && !v.empty()) map[k] = v;
            }
        }
        std::fclose(f);
        return map;
    }

    void SdStorage::SaveInstalledVersions(const std::map<std::string, std::string>& versions)
    {
        std::string path = ResolvePath("/_pico/updater_versions.ini");
        EnsureParentDirs(path);
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return;
        for (const auto& kv : versions)
        {
            std::fprintf(f, "%s=%s\n", kv.first.c_str(), kv.second.c_str());
        }
        std::fflush(f);
        std::fclose(f);
    }

    void SdStorage::RecordInstalledVersion(const std::string& id, const std::string& version)
    {
        if (id.empty() || version.empty()) return;
        auto map = LoadInstalledVersions();
        map[id] = version;
        SaveInstalledVersions(map);
    }

    void SdStorage::SyncPackagesWithDisk(std::vector<UpdatePackage>& pkgs)
    {
        auto versions = LoadInstalledVersions();
        for (auto& p : pkgs)
        {
            std::string full = ResolvePath(p.destRelPath);
            uint32_t sz = 0;
            p.installed = FileExists(full, &sz);
            p.installedSize = p.installed ? sz : 0;

            if (p.installed && !p.hasIcon && EndsWithNoCase(p.destRelPath, ".nds"))
            {
                p.hasIcon = LoadNdsIcon(full, p.iconTiles, p.iconPal);
            }
            else if (!p.installed)
            {
                p.hasIcon = false;
            }

            if (p.id == "updater")
            {
                p.installed = true;
                p.installedVersion = kUpdaterSelfVersion;
            }
            else if (p.installed)
            {
                auto it = versions.find(p.id);
                if (it != versions.end())
                {
                    p.installedVersion = it->second;
                }
                else if (p.expectedSize > 0 && p.installedSize == p.expectedSize && !p.latestVersion.empty())
                {
                    // Exact byte-size match with latest release (e.g., preinstalled from SD Pack!)
                    p.installedVersion = p.latestVersion;
                }
                else
                {
                    p.installedVersion = "installed";
                }
            }
            else
            {
                p.installedVersion.clear();
            }

            if (!p.latestVersion.empty())
            {
                if (!p.installed)
                    p.hasUpdate = true;
                else if (p.installedVersion == "installed")
                    p.hasUpdate = (p.expectedSize == 0 || p.installedSize != p.expectedSize);
                else
                    p.hasUpdate = (CompareVersions(p.installedVersion, p.latestVersion) < 0);
            }
            else
            {
                p.hasUpdate = !p.installed;
            }
        }
    }

    bool SdStorage::ReplaceFileAtomic(const std::string& tmpPath, const std::string& destPath)
    {
        EnsureParentDirs(destPath);
        unlink(destPath.c_str());
        if (rename(tmpPath.c_str(), destPath.c_str()) == 0)
            return true;

        // Fallback if FAT rename fails across edge cases
        if (CopyFileFallback(tmpPath, destPath))
        {
            unlink(tmpPath.c_str());
            return true;
        }
        return false;
    }

    bool SdStorage::IsProtectedPath(const std::string& cleanRelPath)
    {
        std::string lo = cleanRelPath;
        for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return lo == "/" || lo == "/roms" || lo == "/_pico" || lo == "/_pico/tools" || lo == "/_picoboot.nds";
    }

    bool SdStorage::RemoveRecursive(const std::string& fullPath, int depth)
    {
        if (depth > 8) return false;
        struct stat st{};
        if (stat(fullPath.c_str(), &st) != 0) return false;

        if (!S_ISDIR(st.st_mode))
        {
            cothread_yield();
            return unlink(fullPath.c_str()) == 0;
        }

        std::vector<std::string> subDirs;
        std::vector<std::string> files;
        DIR* d = opendir(fullPath.c_str());
        if (!d) return false;
        while (dirent* ent = readdir(d))
        {
            const char* n = ent->d_name;
            if (std::strcmp(n, ".") == 0 || std::strcmp(n, "..") == 0) continue;
            std::string child = (fullPath.back() == '/') ? (fullPath + n) : (fullPath + "/" + n);
            struct stat cst{};
            if (stat(child.c_str(), &cst) == 0 && S_ISDIR(cst.st_mode))
                subDirs.push_back(child);
            else
                files.push_back(child);
        }
        closedir(d);

        for (const auto& f : files)
        {
            cothread_yield();
            if (unlink(f.c_str()) != 0) return false;
        }
        for (const auto& sub : subDirs)
        {
            if (!RemoveRecursive(sub, depth + 1)) return false;
        }
        cothread_yield();
        return rmdir(fullPath.c_str()) == 0;
    }

    std::vector<SdEntry> SdStorage::ListDirectory(const std::string& cleanRelDir)
    {
        std::vector<SdEntry> entries;
        std::string fullDir = ResolvePath(cleanRelDir.empty() ? "/" : cleanRelDir);
        DIR* d = opendir(fullDir.c_str());
        if (!d) return entries;

        while (dirent* ent = readdir(d))
        {
            const char* n = ent->d_name;
            if (std::strcmp(n, ".") == 0 || std::strcmp(n, "..") == 0) continue;
            std::string full = (fullDir.back() == '/') ? (fullDir + n) : (fullDir + "/" + n);
            struct stat st{};
            if (stat(full.c_str(), &st) != 0) continue;

            SdEntry e;
            e.name = n;
            e.isDir = S_ISDIR(st.st_mode);
            e.size = e.isDir ? 0ULL : static_cast<uint64_t>(st.st_size);
            entries.push_back(std::move(e));
        }
        closedir(d);

        std::sort(entries.begin(), entries.end(), [](const SdEntry& a, const SdEntry& b) {
            if (a.isDir != b.isDir) return a.isDir > b.isDir;
            size_t len = std::min(a.name.size(), b.name.size());
            for (size_t i = 0; i < len; ++i)
            {
                int ca = std::tolower(static_cast<unsigned char>(a.name[i]));
                int cb = std::tolower(static_cast<unsigned char>(b.name[i]));
                if (ca != cb) return ca < cb;
            }
            return a.name.size() < b.name.size();
        });
        return entries;
    }

    bool SdStorage::GetFreeSpace(uint64_t& outFreeBytes, uint64_t& outTotalBytes)
    {
        struct statvfs vfs{};
        std::string root = ResolvePath("/");
        if (statvfs(root.c_str(), &vfs) != 0) return false;
        uint64_t bsz = vfs.f_frsize ? static_cast<uint64_t>(vfs.f_frsize) : static_cast<uint64_t>(vfs.f_bsize);
        outFreeBytes = static_cast<uint64_t>(vfs.f_bavail) * bsz;
        outTotalBytes = static_cast<uint64_t>(vfs.f_blocks) * bsz;
        return true;
    }
}
