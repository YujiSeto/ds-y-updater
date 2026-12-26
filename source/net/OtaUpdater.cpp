#include "OtaUpdater.h"
#include "NdsValidator.h"
#include "SdStorage.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <curl/curl.h>

namespace net
{
    namespace
    {
        bool gCurlInit = false;

        struct MemWriteCtx
        {
            std::string* out;
            size_t maxBytes;
        };

        size_t WriteToStringCb(char* ptr, size_t size, size_t nmemb, void* userdata)
        {
            auto* ctx = static_cast<MemWriteCtx*>(userdata);
            size_t bytes = size * nmemb;
            if (ctx->out->size() + bytes > ctx->maxBytes) return 0;
            ctx->out->append(ptr, bytes);
            return bytes;
        }

        struct FileWriteCtx
        {
            FILE* file = nullptr;
            uint64_t written = 0;
        };

        size_t WriteToFileCb(char* ptr, size_t size, size_t nmemb, void* userdata)
        {
            auto* ctx = static_cast<FileWriteCtx*>(userdata);
            size_t bytes = size * nmemb;
            size_t w = std::fwrite(ptr, 1, bytes, ctx->file);
            ctx->written += w;
            return w;
        }

        struct ProgressCtx
        {
            ProgressCallback* cb = nullptr;
            std::string phase;
            uint64_t fallbackTotal = 0;
            uint64_t lastReportedBytes = 0;
            time_t startTime = 0;
            int tick = 0;
            bool cancelled = false;
        };

        int XferInfoCb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t)
        {
            auto* ctx = static_cast<ProgressCtx*>(clientp);
            if (!ctx || !ctx->cb || !(*ctx->cb)) return 0;

            ++ctx->tick;
            uint64_t nowBytes = (dlnow > 0) ? static_cast<uint64_t>(dlnow) : 0;
            uint64_t totBytes = (dltotal > 0) ? static_cast<uint64_t>(dltotal) : ctx->fallbackTotal;

            // Throttle UI redraws to keep Wi-Fi throughput fast while staying responsive to B cancel
            if (nowBytes == 0 || nowBytes >= totBytes ||
                (nowBytes - ctx->lastReportedBytes) >= 16384 || (ctx->tick % 6) == 0)
            {
                ctx->lastReportedBytes = nowBytes;
                TransferProgress prog;
                prog.downloaded = nowBytes;
                prog.total = totBytes;
                time_t elapsed = std::time(nullptr) - ctx->startTime;
                if (elapsed > 0)
                    prog.speedBps = static_cast<uint32_t>(nowBytes / static_cast<uint64_t>(elapsed));
                prog.phase = ctx->phase;

                if (!(*ctx->cb)(prog))
                {
                    ctx->cancelled = true;
                    return 1; // aborts curl_easy_perform cleanly
                }
            }
            return 0;
        }

        void ApplyCommonCurlOpts(CURL* curl, const char* url, ProgressCtx* pctx)
        {
            curl_easy_setopt(curl, CURLOPT_URL, url);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8L);
            curl_easy_setopt(curl, CURLOPT_USERAGENT, "DSYUpdater/1.0 (Nintendo DSi; BlocksDS)");
            // Embedded Nintendo DS/DSi has no OS CA bundle; NDS files are verified via CRC-16 after download
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 256L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 25L);
            curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 16384L);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, XferInfoCb);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, pctx);
        }
    }

    void OtaUpdater::GlobalInit()
    {
        if (!gCurlInit)
        {
            curl_global_init(CURL_GLOBAL_DEFAULT);
            gCurlInit = true;
        }
    }

    void OtaUpdater::GlobalCleanup()
    {
        if (gCurlInit)
        {
            curl_global_cleanup();
            gCurlInit = false;
        }
    }

    bool OtaUpdater::FetchManifest(std::vector<UpdatePackage>& pkgs,
                                   ProgressCallback onProgress,
                                   std::string& outError)
    {
        GlobalInit();
        CURL* curl = curl_easy_init();
        if (!curl)
        {
            outError = "curl init failed";
            return false;
        }

        std::string body;
        body.reserve(4096);
        MemWriteCtx wctx{ &body, 65536 };
        ProgressCtx pctx;
        pctx.cb = &onProgress;
        pctx.phase = "Checking updates.json...";
        pctx.startTime = std::time(nullptr);

        if (onProgress)
        {
            TransferProgress initP;
            initP.phase = pctx.phase;
            onProgress(initP);
        }

        ApplyCommonCurlOpts(curl, kManifestUrl, &pctx);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteToStringCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 25L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);

        if (pctx.cancelled)
        {
            outError = "Cancelled";
            return false;
        }
        if (res != CURLE_OK)
        {
            outError = std::string("Network: ") + curl_easy_strerror(res);
            return false;
        }
        if (httpCode < 200 || httpCode >= 300)
        {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "HTTP %ld", httpCode);
            outError = buf;
            return false;
        }

        int count = ParseManifestJson(body, pkgs);
        if (count <= 0)
        {
            outError = "Invalid updates.json";
            return false;
        }

        SdStorage::SyncPackagesWithDisk(pkgs);
        return true;
    }

    bool OtaUpdater::DownloadAndInstall(UpdatePackage& pkg,
                                        ProgressCallback onProgress,
                                        std::string& outError)
    {
        GlobalInit();
        std::string destPath = SdStorage::ResolvePath(pkg.destRelPath);
        std::string tmpPath  = destPath + ".tmp";
        SdStorage::EnsureParentDirs(destPath);
        unlink(tmpPath.c_str());

        FILE* f = std::fopen(tmpPath.c_str(), "wb");
        if (!f)
        {
            outError = "Cannot create .tmp on SD";
            return false;
        }
        static char stdioBuf[16384];
        std::setvbuf(f, stdioBuf, _IOFBF, sizeof(stdioBuf));

        CURL* curl = curl_easy_init();
        if (!curl)
        {
            std::fclose(f);
            unlink(tmpPath.c_str());
            outError = "curl init failed";
            return false;
        }

        FileWriteCtx wctx{ f, 0 };
        ProgressCtx pctx;
        pctx.cb = &onProgress;
        pctx.phase = "Downloading " + pkg.name + "...";
        pctx.fallbackTotal = pkg.expectedSize;
        pctx.startTime = std::time(nullptr);

        if (onProgress)
        {
            TransferProgress initP;
            initP.total = pkg.expectedSize;
            initP.phase = "Connecting to GitHub...";
            onProgress(initP);
        }

        ApplyCommonCurlOpts(curl, pkg.url.c_str(), &pctx);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteToFileCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);

        std::fflush(f);
        std::fclose(f);

        if (pctx.cancelled)
        {
            unlink(tmpPath.c_str());
            outError = "Download cancelled";
            return false;
        }
        if (res != CURLE_OK)
        {
            unlink(tmpPath.c_str());
            outError = std::string("Download err: ") + curl_easy_strerror(res);
            return false;
        }
        if (httpCode < 200 || httpCode >= 300)
        {
            unlink(tmpPath.c_str());
            char buf[32];
            std::snprintf(buf, sizeof(buf), "HTTP error %ld", httpCode);
            outError = buf;
            return false;
        }

        // Validate .nds header CRC-16 before touching the installed file!
        if (EndsWithNoCase(pkg.destRelPath, ".nds"))
        {
            if (onProgress)
            {
                TransferProgress vp;
                vp.downloaded = wctx.written;
                vp.total = wctx.written;
                vp.phase = "Verifying NDS CRC-16...";
                onProgress(vp);
            }
            std::string verifyErr;
            if (!NdsValidator::VerifyNdsFile(tmpPath, verifyErr))
            {
                unlink(tmpPath.c_str());
                outError = verifyErr + " (old file safe)";
                return false;
            }
        }

        if (onProgress)
        {
            TransferProgress ip;
            ip.downloaded = wctx.written;
            ip.total = wctx.written;
            ip.phase = "Installing to microSD...";
            onProgress(ip);
        }

        if (!SdStorage::ReplaceFileAtomic(tmpPath, destPath))
        {
            unlink(tmpPath.c_str());
            outError = "Failed to replace file";
            return false;
        }

        if (!pkg.latestVersion.empty())
        {
            SdStorage::RecordInstalledVersion(pkg.id, pkg.latestVersion);
            pkg.installedVersion = pkg.latestVersion;
        }
        pkg.installed = true;
        pkg.installedSize = static_cast<uint32_t>(wctx.written);
        pkg.hasUpdate = false;
        if (EndsWithNoCase(pkg.destRelPath, ".nds"))
        {
            pkg.hasIcon = SdStorage::LoadNdsIcon(destPath, pkg.iconTiles, pkg.iconPal);
        }
        return true;
    }
}
