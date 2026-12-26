#include "CoverDownloader.h"
#include "Manifest.h"
#include "OtaUpdater.h"
#include "SdStorage.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <set>
#include <unistd.h>
#include <nds.h>
#include <curl/curl.h>

namespace net
{
    namespace
    {
        struct JpegMemCtx
        {
            std::vector<uint8_t>* buf;
            size_t maxBytes;
            CoverProgress* prog;
        };

        size_t WriteJpegCb(char* ptr, size_t size, size_t nmemb, void* userdata)
        {
            auto* ctx = static_cast<JpegMemCtx*>(userdata);
            if (ctx->prog && ctx->prog->cancelRequested) return 0;
            size_t bytes = size * nmemb;
            if (ctx->buf->size() + bytes > ctx->maxBytes) return 0;
            const auto* b = reinterpret_cast<const uint8_t*>(ptr);
            ctx->buf->insert(ctx->buf->end(), b, b + bytes);
            cothread_yield();
            return bytes;
        }

        int CoverXferCb(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
        {
            auto* prog = static_cast<CoverProgress*>(clientp);
            cothread_yield();
            return (prog && prog->cancelRequested) ? 1 : 0;
        }

        bool FetchGameTdbUrl(CURL* curl, const std::string& url, std::vector<uint8_t>& outJpeg,
                             CoverProgress& prog, bool& outNetError)
        {
            outJpeg.clear();
            outNetError = false;
            JpegMemCtx wctx{ &outJpeg, 512 * 1024, &prog };

            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);

            CURLcode res = curl_easy_perform(curl);
            if (prog.cancelRequested) return false;
            if (res != CURLE_OK)
            {
                outNetError = true;
                return false;
            }

            long code = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
            if (code == 200 && outJpeg.size() >= 64 && outJpeg[0] == 0xFF && outJpeg[1] == 0xD8)
                return true;

            outJpeg.clear();
            return false;
        }

        std::string StripNdsExt(const std::string& name)
        {
            if (name.size() > 4 && EndsWithNoCase(name, ".nds"))
                return name.substr(0, name.size() - 4);
            return name;
        }

        bool HasExistingCover(const char* gameCode, const std::string& fileName)
        {
            std::string byCode = SdStorage::ResolvePath(std::string("/_pico/covers/nds/") + gameCode + ".bmp");
            if (SdStorage::FileExists(byCode)) return true;

            std::string byUser = SdStorage::ResolvePath(std::string("/_pico/covers/user/") + fileName + ".bmp");
            if (SdStorage::FileExists(byUser)) return true;
            return false;
        }
    }

    CoverScanSummary CoverDownloader::ScanRoms(std::vector<RomCoverItem>& outItems,
                                               CoverScanProgress* scanProg)
    {
        outItems.clear();
        CoverScanSummary sum;
        if (scanProg)
        {
            scanProg->scannedFiles = 0;
            scanProg->retailFound = 0;
        }

        // Detect games folder (prefer /_pico/config.json -> /roms -> /games -> /nds -> /)
        std::string pref = SdStorage::LoadGamesFolderFromPicoConfig();
        const char* candidates[5] = { pref.c_str(), "/roms", "/games", "/nds", "/" };
        std::string chosenDir;
        for (int i = 0; i < 5; ++i)
        {
            if (!candidates[i] || !candidates[i][0]) continue;
            std::string full = SdStorage::ResolvePath(candidates[i]);
            if (SdStorage::DirExists(full))
            {
                sum.folder = candidates[i];
                chosenDir = full;
                break;
            }
        }
        if (chosenDir.empty()) return sum;

        DIR* d = opendir(chosenDir.c_str());
        if (!d) return sum;

        std::set<std::string> seenCodes;
        while (dirent* ent = readdir(d))
        {
            if (scanProg && scanProg->cancelRequested) break;
            if (ent->d_name[0] == '.') continue;
            std::string fname = ent->d_name;
            if (!EndsWithNoCase(fname, ".nds")) continue;
            if (fname == "_picoboot.nds") continue;

            if (scanProg) ++scanProg->scannedFiles;
            cothread_yield();

            std::string fullPath = (chosenDir.back() == '/') ? (chosenDir + fname) : (chosenDir + "/" + fname);
            FILE* f = std::fopen(fullPath.c_str(), "rb");
            if (!f) continue;

            uint8_t hdr[16] = {};
            size_t n = std::fread(hdr, 1, sizeof(hdr), f);
            std::fclose(f);
            if (n < 16) continue;

            char code[5] = {
                static_cast<char>(hdr[0x0C]),
                static_cast<char>(hdr[0x0D]),
                static_cast<char>(hdr[0x0E]),
                static_cast<char>(hdr[0x0F]),
                '\0'
            };

            // Skip homebrew ("####") or malformed headers
            if (!CoverImage::IsValidGameCode(code)) continue;

            // Avoid downloading the same GameCode twice if duplicate ROMs exist
            if (!seenCodes.insert(code).second) continue;

            RomCoverItem item;
            item.fileName = fname;
            item.displayName = StripNdsExt(fname);
            std::memcpy(item.gameCode, code, 5);
            item.hasCover = HasExistingCover(code, fname);
            outItems.push_back(item);
            if (scanProg) ++scanProg->retailFound;
            cothread_yield();
        }
        closedir(d);

        std::sort(outItems.begin(), outItems.end(), [](const RomCoverItem& a, const RomCoverItem& b) {
            return a.displayName < b.displayName;
        });

        sum.totalRoms = static_cast<int>(outItems.size());
        for (const auto& it : outItems)
        {
            if (it.hasCover) ++sum.haveCovers;
            else ++sum.missingCovers;
        }
        return sum;
    }

    bool CoverDownloader::DownloadCovers(std::vector<RomCoverItem>& items,
                                         bool redownloadAll,
                                         CoverProgress& prog,
                                         std::string& outError)
    {
        std::vector<size_t> queue;
        for (size_t i = 0; i < items.size(); ++i)
        {
            if (redownloadAll || !items[i].hasCover)
                queue.push_back(i);
        }

        prog.current = 0;
        prog.total = static_cast<int>(queue.size());
        prog.downloaded = 0;
        prog.notFound = 0;
        prog.hasPreview = false;

        if (queue.empty())
            return true;

        OtaUpdater::GlobalInit();
        CURL* curl = curl_easy_init();
        if (!curl)
        {
            outError = "curl init failed";
            return false;
        }

        // Single persistent HTTP/1.1 Keep-Alive TLS 1.2 session to art.gametdb.com!
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 4L);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "DSYUpdater/1.5 (Nintendo DSi; BlocksDS)");
        curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
        curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2 | CURL_SSLVERSION_MAX_TLSv1_2);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteJpegCb);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, CoverXferCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &prog);

        std::string coversDir = SdStorage::ResolvePath("/_pico/covers/nds");
        SdStorage::EnsureDir(coversDir);

        std::vector<uint8_t> jpegBuf;
        jpegBuf.reserve(48 * 1024);
        std::vector<uint8_t> bmpBuf;
        bmpBuf.reserve(kPicoBmpFileSize);

        int consecutiveNetErrors = 0;

        for (size_t qi = 0; qi < queue.size(); ++qi)
        {
            if (prog.cancelRequested) break;

            auto& item = items[queue[qi]];
            prog.current = static_cast<int>(qi + 1);
            prog.SetGame(item.displayName.c_str(), item.gameCode);
            cothread_yield();

            // Build prioritized region fallback list (primary -> EN -> US)
            std::vector<const char*> regions;
            const char* primary = CoverImage::GameTdbRegionFromCode(item.gameCode[3]);
            regions.push_back(primary);
            if (std::strcmp(primary, "EN") != 0) regions.push_back("EN");
            if (std::strcmp(primary, "US") != 0) regions.push_back("US");

            bool fetched = false;
            bool hadNetErr = false;

            // Try fast 160x144 `cover` first (~14KB each!), then `coverM` fallback
            const char* variants[2] = { "cover", "coverM" };
            for (const char* reg : regions)
            {
                if (fetched || prog.cancelRequested) break;
                for (const char* var : variants)
                {
                    if (prog.cancelRequested) break;
                    std::string url = std::string("https://art.gametdb.com/ds/") +
                                      var + "/" + reg + "/" + item.gameCode + ".jpg";
                    bool netErr = false;
                    if (FetchGameTdbUrl(curl, url, jpegBuf, prog, netErr))
                    {
                        fetched = true;
                        break;
                    }
                    if (netErr)
                    {
                        hadNetErr = true;
                        break; // don't hammer all variants if network dropped
                    }
                }
            }

            if (prog.cancelRequested) break;

            if (fetched)
            {
                consecutiveNetErrors = 0;
                static uint16_t thumbTmp[kCoverThumbW * kCoverThumbH];
                if (CoverImage::JpegToPicoBmp(jpegBuf.data(), jpegBuf.size(), bmpBuf, thumbTmp))
                {
                    std::string destPath = coversDir + "/" + item.gameCode + ".bmp";
                    std::string tmpPath  = destPath + ".tmp";
                    FILE* f = std::fopen(tmpPath.c_str(), "wb");
                    if (f)
                    {
                        size_t w = std::fwrite(bmpBuf.data(), 1, bmpBuf.size(), f);
                        std::fflush(f);
                        std::fclose(f);
                        if (w == bmpBuf.size() && SdStorage::ReplaceFileAtomic(tmpPath, destPath))
                        {
                            std::memcpy(prog.preview53x48, thumbTmp, sizeof(thumbTmp));
                            prog.hasPreview = true;
                            item.hasCover = true;
                            prog.downloaded = prog.downloaded + 1;
                        }
                        else
                        {
                            unlink(tmpPath.c_str());
                            prog.notFound = prog.notFound + 1;
                        }
                    }
                }
                else
                {
                    prog.notFound = prog.notFound + 1;
                }
            }
            else
            {
                prog.notFound = prog.notFound + 1;
                if (hadNetErr)
                {
                    if (++consecutiveNetErrors >= 4)
                    {
                        outError = "Connection lost during cover batch";
                        curl_easy_cleanup(curl);
                        return false;
                    }
                }
            }
            cothread_yield();
        }

        curl_easy_cleanup(curl);
        if (prog.cancelRequested)
        {
            outError = "Cancelled (saved covers kept)";
            return false;
        }
        return true;
    }
}
