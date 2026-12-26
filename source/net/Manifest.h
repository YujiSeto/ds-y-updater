#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace net
{
    constexpr const char* kUpdaterSelfVersion = "v1.3.1";
    constexpr const char* kManifestUrl = "https://yujiseto.github.io/ds-y-launcher/updates.json";

    struct UpdatePackage
    {
        std::string id;
        std::string shortName;
        std::string name;
        std::string desc;
        std::string latestVersion;
        std::string installedVersion;
        std::string destRelPath;
        std::string url;
        uint32_t expectedSize = 0;
        uint32_t installedSize = 0;
        bool installed = false;
        bool hasUpdate = false;
        bool hasIcon = false;
        uint8_t iconTiles[512] = {};
        uint16_t iconPal[16] = {};
    };

    inline std::vector<UpdatePackage> DefaultPackages()
    {
        return {
            {
                "launcher",
                "Launcher",
                "DS Y Launcher",
                "Minimalist DS Dark/Light menu for DSpico",
                "", "",
                "/_picoboot.nds",
                "https://github.com/YujiSeto/ds-y-launcher/releases/latest/download/_picoboot.nds",
                0, 0, false, false, false, {}, {}
            },
            {
                "checkpoint",
                "Checkpoint",
                "DS Y Checkpoint",
                "Save Manager, MKDS Editor & Value Search",
                "", "",
                "/_pico/tools/DSYCheckpoint.nds",
                "https://github.com/YujiSeto/ds-y-checkpoint/releases/latest/download/DSYCheckpoint.nds",
                0, 0, false, false, false, {}, {}
            },
            {
                "updater",
                "Updater",
                "DS Y Updater",
                "OTA GitHub Updater & Browser Wi-Fi Drop",
                "", kUpdaterSelfVersion,
                "/_pico/tools/DSYUpdater.nds",
                "https://github.com/YujiSeto/ds-y-updater/releases/latest/download/DSYUpdater.nds",
                0, 0, true, false, false, {}, {}
            },
            {
                "pktool",
                "PKTool",
                "PKTool (Pokemon)",
                "Gen 1-5 Save Editor, Legality & SD Bank",
                "", "",
                "/_pico/tools/PKTool.nds",
                "https://github.com/pioacosta/PKTool/releases/latest/download/PKTool.nds",
                0, 0, false, false, false, {}, {}
            },
            {
                "boxart",
                "Boxart",
                "TwilightBoxart",
                "Wi-Fi Nintendo DS Game Cover Downloader",
                "", "",
                "/_pico/tools/TwilightBoxart.nds",
                "https://github.com/KirovAir/TwilightBoxart/releases/latest/download/TwilightBoxart-DS-DSi.nds",
                0, 0, false, false, false, {}, {}
            }
        };
    }

    inline std::vector<int> ParseSemverParts(const std::string& v)
    {
        std::vector<int> parts;
        int cur = 0;
        bool inNum = false;
        for (char ch : v)
        {
            if (ch >= '0' && ch <= '9')
            {
                cur = cur * 10 + (ch - '0');
                inNum = true;
            }
            else if (inNum)
            {
                parts.push_back(cur);
                cur = 0;
                inNum = false;
            }
        }
        if (inNum) parts.push_back(cur);
        while (parts.size() < 3) parts.push_back(0);
        return parts;
    }

    // Returns < 0 if installed < latest, 0 if equal, > 0 if installed > latest
    inline int CompareVersions(const std::string& installed, const std::string& latest)
    {
        if (latest.empty()) return 0;
        if (installed.empty()) return -1;
        auto a = ParseSemverParts(installed);
        auto b = ParseSemverParts(latest);
        size_t n = std::max(a.size(), b.size());
        for (size_t i = 0; i < n; ++i)
        {
            int va = (i < a.size()) ? a[i] : 0;
            int vb = (i < b.size()) ? b[i] : 0;
            if (va != vb) return va < vb ? -1 : 1;
        }
        return 0;
    }

    inline bool EndsWithNoCase(const std::string& s, const char* suffix)
    {
        size_t slen = std::strlen(suffix);
        if (s.size() < slen) return false;
        size_t off = s.size() - slen;
        for (size_t i = 0; i < slen; ++i)
        {
            if (std::tolower(static_cast<unsigned char>(s[off + i])) !=
                std::tolower(static_cast<unsigned char>(suffix[i])))
                return false;
        }
        return true;
    }

    inline std::string FormatBytes(uint64_t bytes)
    {
        char buf[32];
        if (bytes >= 1024ULL * 1024ULL)
        {
            uint32_t mb10 = static_cast<uint32_t>((bytes * 10ULL) / (1024ULL * 1024ULL));
            std::snprintf(buf, sizeof(buf), "%lu.%lu MB",
                          static_cast<unsigned long>(mb10 / 10),
                          static_cast<unsigned long>(mb10 % 10));
        }
        else if (bytes >= 1024ULL)
        {
            std::snprintf(buf, sizeof(buf), "%lu KB", static_cast<unsigned long>(bytes / 1024ULL));
        }
        else
        {
            std::snprintf(buf, sizeof(buf), "%lu B", static_cast<unsigned long>(bytes));
        }
        return buf;
    }

    // URL percent-decoder (+ -> space when decodePlus == true)
    inline std::string UrlDecode(const std::string& in, bool decodePlus = true)
    {
        auto hexVal = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        std::string out;
        out.reserve(in.size());
        for (size_t i = 0; i < in.size(); ++i)
        {
            if (in[i] == '%' && i + 2 < in.size())
            {
                int hi = hexVal(in[i + 1]);
                int lo = hexVal(in[i + 2]);
                if (hi >= 0 && lo >= 0)
                {
                    out.push_back(static_cast<char>((hi << 4) | lo));
                    i += 2;
                    continue;
                }
            }
            else if (decodePlus && in[i] == '+')
            {
                out.push_back(' ');
                continue;
            }
            out.push_back(in[i]);
        }
        return out;
    }

    // Normalizes a relative SD path ("/" or "/roms/game.nds"). Rejects path traversal ("..").
    inline bool SanitizeRelPath(const std::string& raw, std::string& outClean)
    {
        std::string p = raw;
        for (char& c : p)
        {
            if (c == '\\') c = '/';
            if (c == '\0' || c == '\r' || c == '\n') return false;
        }
        std::vector<std::string> parts;
        size_t i = 0;
        while (i < p.size())
        {
            while (i < p.size() && p[i] == '/') ++i;
            size_t j = i;
            while (j < p.size() && p[j] != '/') ++j;
            if (j > i)
            {
                std::string seg = p.substr(i, j - i);
                if (seg == "..") return false;
                if (seg != ".") parts.push_back(seg);
            }
            i = j;
        }
        if (parts.empty())
        {
            outClean = "/";
            return true;
        }
        outClean.clear();
        for (const auto& s : parts)
        {
            outClean.push_back('/');
            outClean += s;
        }
        return true;
    }

    // Lightweight JSON helpers for parsing updates.json cleanly without external deps
    namespace detail
    {
        inline bool ReadJsonString(const std::string& s, size_t& pos, std::string& out)
        {
            while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
            if (pos >= s.size() || s[pos] != '"') return false;
            ++pos;
            out.clear();
            while (pos < s.size())
            {
                char c = s[pos++];
                if (c == '"') return true;
                if (c == '\\' && pos < s.size())
                {
                    char e = s[pos++];
                    if (e == '"' || e == '\\' || e == '/') out.push_back(e);
                    else if (e == 'n') out.push_back('\n');
                    else if (e == 't') out.push_back('\t');
                    else out.push_back(e);
                }
                else
                {
                    out.push_back(c);
                }
            }
            return false;
        }

        inline bool ExtractJsonFieldStr(const std::string& obj, const char* key, std::string& out)
        {
            std::string pat = std::string("\"") + key + "\"";
            size_t p = obj.find(pat);
            if (p == std::string::npos) return false;
            p = obj.find(':', p + pat.size());
            if (p == std::string::npos) return false;
            ++p;
            return ReadJsonString(obj, p, out);
        }

        inline bool ExtractJsonFieldU32(const std::string& obj, const char* key, uint32_t& out)
        {
            std::string pat = std::string("\"") + key + "\"";
            size_t p = obj.find(pat);
            if (p == std::string::npos) return false;
            p = obj.find(':', p + pat.size());
            if (p == std::string::npos) return false;
            ++p;
            while (p < obj.size() && std::isspace(static_cast<unsigned char>(obj[p]))) ++p;
            if (p >= obj.size() || !std::isdigit(static_cast<unsigned char>(obj[p]))) return false;
            out = static_cast<uint32_t>(std::strtoul(obj.c_str() + p, nullptr, 10));
            return true;
        }
    }

    // Parses updates.json and merges updates into `pkgs`. Returns number of parsed package entries.
    inline int ParseManifestJson(const std::string& json, std::vector<UpdatePackage>& pkgs)
    {
        size_t arrKey = json.find("\"packages\"");
        if (arrKey == std::string::npos) return 0;
        size_t arrStart = json.find('[', arrKey);
        if (arrStart == std::string::npos) return 0;

        int parsed = 0;
        size_t pos = arrStart + 1;
        while (pos < json.size())
        {
            while (pos < json.size() && json[pos] != '{' && json[pos] != ']') ++pos;
            if (pos >= json.size() || json[pos] == ']') break;

            // Find matching '}' respecting quoted strings
            size_t objStart = pos;
            int depth = 0;
            bool inStr = false;
            while (pos < json.size())
            {
                char c = json[pos++];
                if (inStr)
                {
                    if (c == '\\' && pos < json.size()) { ++pos; continue; }
                    if (c == '"') inStr = false;
                }
                else
                {
                    if (c == '"') inStr = true;
                    else if (c == '{') ++depth;
                    else if (c == '}') { if (--depth == 0) break; }
                }
            }

            std::string obj = json.substr(objStart, pos - objStart);
            std::string id, name, desc, ver, dest, url;
            uint32_t sz = 0;

            if (!detail::ExtractJsonFieldStr(obj, "id", id) ||
                !detail::ExtractJsonFieldStr(obj, "url", url) ||
                !detail::ExtractJsonFieldStr(obj, "dest", dest))
            {
                continue;
            }

            std::string cleanDest;
            if (!SanitizeRelPath(dest, cleanDest) || cleanDest == "/") continue;

            detail::ExtractJsonFieldStr(obj, "name", name);
            detail::ExtractJsonFieldStr(obj, "desc", desc);
            detail::ExtractJsonFieldStr(obj, "version", ver);
            detail::ExtractJsonFieldU32(obj, "size", sz);

            UpdatePackage* target = nullptr;
            for (auto& p : pkgs)
            {
                if (p.id == id) { target = &p; break; }
            }
            if (!target)
            {
                pkgs.push_back(UpdatePackage{});
                target = &pkgs.back();
                target->id = id;
            }

            if (!name.empty()) target->name = name;
            if (target->shortName.empty()) target->shortName = !name.empty() ? name : id;
            if (!desc.empty()) target->desc = desc;
            target->latestVersion = ver;
            target->destRelPath = cleanDest;
            target->url = url;
            target->expectedSize = sz;
            ++parsed;
        }
        return parsed;
    }
}
