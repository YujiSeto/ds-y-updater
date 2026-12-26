#include "OtaUpdater.h"
#include "NdsValidator.h"
#include "SdStorage.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <nds.h>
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
            TransferProgress* prog;
        };

        size_t WriteToStringCb(char* ptr, size_t size, size_t nmemb, void* userdata)
        {
            auto* ctx = static_cast<MemWriteCtx*>(userdata);
            if (ctx->prog && ctx->prog->cancelRequested) return 0;
            size_t bytes = size * nmemb;
            if (ctx->out->size() + bytes > ctx->maxBytes) return 0;
            ctx->out->append(ptr, bytes);
            if (ctx->prog) ctx->prog->downloaded = ctx->out->size();
            cothread_yield();
            return bytes;
        }

        struct FileWriteCtx
        {
            FILE* file = nullptr;
            uint64_t written = 0;
            TransferProgress* prog = nullptr;
            time_t startTime = 0;
        };

        size_t WriteToFileCb(char* ptr, size_t size, size_t nmemb, void* userdata)
        {
            auto* ctx = static_cast<FileWriteCtx*>(userdata);
            if (ctx->prog && ctx->prog->cancelRequested) return 0;
            size_t bytes = size * nmemb;
            size_t w = std::fwrite(ptr, 1, bytes, ctx->file);
            ctx->written += w;
            if (ctx->prog)
            {
                ctx->prog->downloaded = ctx->written;
                time_t elapsed = std::time(nullptr) - ctx->startTime;
                if (elapsed > 0)
                    ctx->prog->speedBps = static_cast<uint32_t>(ctx->written / static_cast<uint64_t>(elapsed));
            }
            cothread_yield();
            return w;
        }

        struct ProgressCtx
        {
            TransferProgress* prog = nullptr;
            uint64_t fallbackTotal = 0;
            time_t startTime = 0;
        };

        int XferInfoCb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t)
        {
            auto* ctx = static_cast<ProgressCtx*>(clientp);
            if (!ctx || !ctx->prog) return 0;
            if (ctx->prog->cancelRequested) return 1;

            if (dlnow > 0) ctx->prog->downloaded = static_cast<uint64_t>(dlnow);
            if (dltotal > 0) ctx->prog->total = static_cast<uint64_t>(dltotal);
            else if (ctx->fallbackTotal > 0) ctx->prog->total = ctx->fallbackTotal;

            time_t elapsed = std::time(nullptr) - ctx->startTime;
            if (elapsed > 0 && dlnow > 0)
                ctx->prog->speedBps = static_cast<uint32_t>(static_cast<uint64_t>(dlnow) / static_cast<uint64_t>(elapsed));

            cothread_yield();
            return ctx->prog->cancelRequested ? 1 : 0;
        }

        void ApplyCommonCurlOpts(CURL* curl, const char* url, ProgressCtx* pctx)
        {
            curl_easy_setopt(curl, CURLOPT_URL, url);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8L);
            curl_easy_setopt(curl, CURLOPT_USERAGENT, "DSYUpdater/1.3 (Nintendo DSi; BlocksDS)");

            // Force IPv4 (avoids IPv6 Happy Eyeballs stalls on link-local DSi netif)
            curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);

            // Use TLS 1.2 (much lighter stack & CPU on ARM9 than TLS 1.3; fully supported by GitHub)
            curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2 | CURL_SSLVERSION_MAX_TLSv1_2);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 12L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 256L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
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
                                   TransferProgress& prog,
                                   std::string& outError)
    {
        // Initialize libcurl lazily AFTER Wi-Fi / lwIP is already up!
        GlobalInit();
        CURL* curl = curl_easy_init();
        if (!curl)
        {
            outError = "curl init failed";
            return false;
        }

        prog.downloaded = 0;
        prog.total = 0;
        prog.speedBps = 0;
        prog.SetPhase("Fetching updates.json...");

        std::string body;
        body.reserve(4096);
        MemWriteCtx wctx{ &body, 65536, &prog };
        ProgressCtx pctx{ &prog, 0, std::time(nullptr) };

        ApplyCommonCurlOpts(curl, kManifestUrl, &pctx);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteToStringCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);

        if (prog.cancelRequested)
        {
            outError = "Cancelled";
            return false;
        }
        if (res != CURLE_OK)
        {
            outError = std::string("Net: ") + curl_easy_strerror(res);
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
                                        TransferProgress& prog,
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

        prog.downloaded = 0;
        prog.total = pkg.expectedSize;
        prog.speedBps = 0;
        std::string dlLabel = "Downloading " + pkg.shortName + "...";
        prog.SetPhase(dlLabel.c_str());

        time_t now = std::time(nullptr);
        FileWriteCtx wctx{ f, 0, &prog, now };
        ProgressCtx pctx{ &prog, pkg.expectedSize, now };

        ApplyCommonCurlOpts(curl, pkg.url.c_str(), &pctx);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteToFileCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);

        std::fflush(f);
        std::fclose(f);

        if (prog.cancelRequested)
        {
            unlink(tmpPath.c_str());
            outError = "Download cancelled";
            return false;
        }
        if (res != CURLE_OK)
        {
            unlink(tmpPath.c_str());
            outError = std::string("Net: ") + curl_easy_strerror(res);
            return false;
        }
        if (httpCode < 200 || httpCode >= 300)
        {
            unlink(tmpPath.c_str());
            char buf[32];
            std::snprintf(buf, sizeof(buf), "HTTP %ld", httpCode);
            outError = buf;
            return false;
        }

        if (EndsWithNoCase(pkg.destRelPath, ".nds"))
        {
            prog.downloaded = wctx.written;
            prog.total = wctx.written;
            prog.SetPhase("Verifying NDS CRC-16...");
            cothread_yield();

            std::string verifyErr;
            if (!NdsValidator::VerifyNdsFile(tmpPath, verifyErr))
            {
                unlink(tmpPath.c_str());
                outError = verifyErr + " (old file safe)";
                return false;
            }
        }

        prog.SetPhase("Installing to microSD...");
        cothread_yield();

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
