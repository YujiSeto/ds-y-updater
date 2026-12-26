#include <nds.h>
#include <fat.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "ui/Theme.h"
#include "ui/Sprites.h"
#include "ui/Canvas.h"
#include "ui/QrCode.h"
#include "net/Manifest.h"
#include "net/SdStorage.h"
#include "net/WifiManager.h"
#include "net/OtaUpdater.h"
#include "net/HttpFileServer.h"
#include "net/MdnsResponder.h"
#include "net/CoverDownloader.h"

using namespace ui;
using namespace net;

namespace
{
    alignas(4) uint16_t gTopBackBuf[kScreenW * kScreenH];
    alignas(4) uint16_t gBotBackBuf[kScreenW * kScreenH];
    // Dedicated 64 KB EWRAM stack for libcurl + mbedTLS + async ROM scanner
    alignas(8) uint8_t gOtaWorkerStack[64 * 1024];
    int gTopBgId = 0;
    int gBotBgId = 0;

    enum class ScreenMode : uint8_t
    {
        Hub = 0,
        Covers,
        WifiDrop,
        SdExplorer,
        WifiScan,
        WifiPassword
    };

    struct Rect
    {
        int x, y, w, h;
        bool Contains(int px, int py) const
        {
            return px >= x && px < x + w && py >= y && py < y + h;
        }
    };

    struct AppState
    {
        bool darkTheme = true;
        bool running = true;
        bool fatOk = false;
        bool menuOpen = false;
        int menuSel = 0;

        ScreenMode mode = ScreenMode::Hub;
        ScreenMode wifiReturnMode = ScreenMode::Hub;
        std::vector<UpdatePackage> pkgs; // 0..3: Launcher, Checkpoint, Updater, PKLab
        int gridSel = 0;                 // 0..3 = apps, 4 = Covers, 5 = Wi-Fi Drop

        WifiManager wifi;
        HttpFileServer server;
        MdnsResponder mdns;
        QrCodeV2 dropQr;
        std::string dropQrUrl;
        bool dropUserStopped = false;

        // Wi-Fi Scanner & Touch/D-Pad Keyboard state
        std::vector<ScannedAp> scannedAps;
        int apSel = 0;
        int apScroll = 0;
        int scanRefreshTick = 0;
        ScannedAp targetAp;
        std::string passInput;
        int kbPage = 0; // 0=lower, 1=upper, 2=symbols
        int kbRow = 1;
        int kbCol = 0;
        int cursorBlink = 0;

        bool autoChecked = false;
        bool manifestLoaded = false;

        // Live transfer / worker overlays
        bool otaBusy = false;
        bool coverScanBusy = false;
        bool coverBusy = false;
        int otaAnimTick = 0;
        TransferProgress otaProg;
        DropTransferState dropProg;

        // Built-in DS Box Art Cover Downloader state
        bool coversScanned = false;
        CoverScanSummary coverSum;
        CoverScanProgress coverScanProg;
        std::vector<RomCoverItem> coverItems;
        CoverProgress coverProg;

        // Offline SD Explorer state
        std::string expDir = "/_pico/tools";
        std::vector<SdEntry> expEntries;
        int expSel = 0;
        int expScroll = 0;
        int expJumpIdx = 0;
        uint64_t expFreeBytes = 0;
        uint64_t expTotalBytes = 0;
        bool expHasSpace = false;
        bool expConfirmOpen = false;
        int expConfirmSel = 0; // 0 = Cancel (safe default), 1 = Delete

        // Toast banner
        std::string toastText;
        uint16_t toastColor = 0;
        int toastTimer = 0;
    };

    // Keep AppState in static EWRAM BSS (0 bytes on the 15 KB ARM9 DTCM stack!)
    AppState gApp;

    const ThemePalette& ActiveTheme(const AppState& app)
    {
        return app.darkTheme ? kDarkTheme : kLightTheme;
    }

    void ShowToast(AppState& app, const std::string& msg, uint16_t color, int frames = 170)
    {
        app.toastText = msg;
        app.toastColor = color;
        app.toastTimer = frames;
    }

    void FlushScreens()
    {
        // CRITICAL: BlocksDS dswifi runs lwIP (DHCP/TCP/UDP) in cooperative cothreads!
        // Always yield via cothread_yield_irq(IRQ_VBLANK), never bare swiWaitForVBlank().
        cothread_yield_irq(IRQ_VBLANK);
        dmaCopyHalfWords(3, gTopBackBuf, bgGetGfxPtr(gTopBgId), sizeof(gTopBackBuf));
        dmaCopyHalfWords(3, gBotBackBuf, bgGetGfxPtr(gBotBgId), sizeof(gBotBackBuf));
    }

    void ReadBatteryStatus(int& outBars, bool& outCharging)
    {
        uint32_t lvl = getBatteryLevel();
        outCharging = (lvl & BIT(7)) != 0;
        uint32_t raw = lvl & 0x0Fu;
        if (isDSiMode())
        {
            if (raw >= 15)      outBars = 4;
            else if (raw >= 11) outBars = 3;
            else if (raw >= 7)  outBars = 2;
            else                outBars = 1;
        }
        else
        {
            outBars = (raw > 1) ? 4 : 1;
        }
    }

    SpriteId PackageSprite(const std::string& id)
    {
        if (id == "launcher")   return SpriteId::Launcher;
        if (id == "checkpoint") return SpriteId::Save;
        if (id == "updater")    return SpriteId::Cloud;
        if (id == "pklab")      return SpriteId::Lab;
        return SpriteId::Tool;
    }

    std::string ExplorerEntryRelPath(const AppState& app, int idx)
    {
        if (idx < 0 || idx >= static_cast<int>(app.expEntries.size())) return "/";
        const auto& e = app.expEntries[idx];
        return (app.expDir == "/") ? ("/" + e.name) : (app.expDir + "/" + e.name);
    }

    SpriteId ExplorerEntrySprite(const SdEntry& e)
    {
        if (e.isDir) return SpriteId::Folder;
        if (EndsWithNoCase(e.name, ".sav")) return SpriteId::Save;
        if (e.name == "_picoboot.nds") return SpriteId::Launcher;
        if (e.name.find("PKLab") != std::string::npos || e.name.find("PKTool") != std::string::npos)
            return SpriteId::Lab;
        if (e.name.find("Updater") != std::string::npos) return SpriteId::Cloud;
        if (e.name.find("Checkpoint") != std::string::npos) return SpriteId::Save;
        return SpriteId::Tool;
    }

    const char* SecurityLabel(uint8_t sec)
    {
        switch (sec)
        {
            case 0: return "OPEN";
            case 1: return "WEP";
            case 2: return "WPA!";
            case 3: return "WPA2";
            default: return "UNK";
        }
    }

    int CountAvailableUpdates(const AppState& app)
    {
        int n = 0;
        for (const auto& p : app.pkgs)
            if (p.hasUpdate) ++n;
        return n;
    }

    bool IsWifiConnecting(const AppState& app)
    {
        auto st = app.wifi.GetState();
        return st == WifiState::Connecting || st == WifiState::ScanningCustom || st == WifiState::ScanningList;
    }

    // -------------------------------------------------------------------------
    // Top Screen Rendering
    // -------------------------------------------------------------------------
    void DrawTopStatusBar(Canvas& c, const AppState& app, const ThemePalette& t)
    {
        c.FillRect(0, 0, kScreenW, 18, t.statusBar);
        c.DrawHLine(0, 18, kScreenW, t.cardBorder);

        c.BlitSprite16(4, 1, SpriteId::Cloud, t);
        c.DrawText(23, 5, "DS Y Updater", t.text, 1);

        // Live Wi-Fi status indicator dot
        uint16_t wifiDot = t.textSubtle;
        if (app.wifi.IsConnected()) wifiDot = t.emerald;
        else if (IsWifiConnecting(app)) wifiDot = t.gold;
        else if (app.wifi.GetState() == WifiState::Failed) wifiDot = t.rose;
        c.DrawRoundedFill(184, 6, 6, 6, 2, wifiDot);

        time_t now = time(nullptr);
        struct tm* lt = localtime(&now);
        char clk[16];
        if (lt) std::snprintf(clk, sizeof(clk), "%02d:%02d", lt->tm_hour, lt->tm_min);
        else    std::snprintf(clk, sizeof(clk), "--:--");
        c.DrawTextRight(232, 5, clk, t.textMuted, 1);

        int bars = 4;
        bool chg = false;
        ReadBatteryStatus(bars, chg);
        c.DrawBattery(236, 5, bars, chg, t);
    }

    void DrawProgressBar(Canvas& c, int x, int y, int w, int h, uint64_t done, uint64_t total,
                         uint16_t fillCol, const ThemePalette& t, int animTick = 0)
    {
        c.DrawRoundedRect(x, y, w, h, 4, t.statusBar, t.cardBorder);
        int innerW = w - 4;
        if (total > 0 && innerW > 0)
        {
            uint64_t clamped = std::min(done, total);
            int fillW = static_cast<int>((clamped * static_cast<uint64_t>(innerW)) / total);
            if (fillW > 0)
                c.DrawRoundedFill(x + 2, y + 2, std::max(4, fillW), h - 4, 2, fillCol);
        }
        else if (innerW > 36)
        {
            // Smooth animated bouncing bar so user always sees the app is alive!
            int barW = innerW / 3;
            int span = innerW - barW;
            int cycle = (animTick * 2) % (span * 2);
            int offset = (cycle <= span) ? cycle : (span * 2 - cycle);
            c.DrawRoundedFill(x + 2 + offset, y + 2, barW, h - 4, 2, fillCol);
        }
    }

    void DrawTopScreen(Canvas& c, const AppState& app)
    {
        const auto& t = ActiveTheme(app);
        c.Clear(t.bg);
        DrawTopStatusBar(c, app, t);

        if (!app.fatOk)
        {
            c.DrawRoundedRect(14, 52, 228, 86, 8, t.card, t.rose);
            c.DrawTextCentered(128, 76, "microSD Not Mounted", t.rose, 1);
            c.DrawTextCentered(128, 94, "Launch via DSpico / DLDI loader.", t.textMuted, 1);
            return;
        }

        // Non-blocking async ROM folder scan overlay
        if (app.coverScanBusy)
        {
            c.DrawRoundedRect(14, 38, 228, 114, 10, t.card, t.sky);
            c.BlitSprite16(120, 48, SpriteId::Cover, t);
            c.DrawTextCentered(128, 72, "Scanning DS ROMs...", t.text, 1);

            DrawProgressBar(c, 28, 90, 200, 12, 0, 0, t.sky, t, app.otaAnimTick);

            char scanLine[48];
            std::snprintf(scanLine, sizeof(scanLine), "Checked: %d files  (%d games)",
                          static_cast<int>(app.coverScanProg.scannedFiles),
                          static_cast<int>(app.coverScanProg.retailFound));
            c.DrawTextCentered(128, 111, scanLine, t.textMuted, 1);
            c.DrawTextCentered(128, 132,
                               app.coverScanProg.cancelRequested ? "Stopping scan..." : "Press B to Cancel",
                               app.coverScanProg.cancelRequested ? t.rose : t.textSubtle, 1);
            return;
        }

        // Active cover batch download progress card (with LIVE 53x48 RGB555 cover preview!)
        if (app.coverBusy)
        {
            c.DrawRoundedRect(10, 26, 236, 134, 10, t.card, t.sky);
            c.DrawText(20, 35, "Downloading DS Box Art", t.text, 1);

            c.DrawRoundedRect(18, 52, 57, 52, 5, t.statusBar, app.coverProg.hasPreview ? t.emerald : t.cardBorder);
            if (app.coverProg.hasPreview)
            {
                for (int ty = 0; ty < kCoverThumbH; ++ty)
                    for (int tx = 0; tx < kCoverThumbW; ++tx)
                        c.PutPixel(20 + tx, 54 + ty, app.coverProg.preview53x48[ty * kCoverThumbW + tx]);
            }
            else
            {
                c.BlitSprite16(38, 70, SpriteId::Cover, t);
            }

            int cur = app.coverProg.current;
            int tot = app.coverProg.total;
            int dl  = app.coverProg.downloaded;
            int nf  = app.coverProg.notFound;

            c.DrawTextClipped(84, 54, 152, app.coverProg.currentGame[0] ? app.coverProg.currentGame : "Connecting GameTDB...", t.text, 1);
            char codeLine[32];
            std::snprintf(codeLine, sizeof(codeLine), "ID: %s   (%d / %d)",
                          app.coverProg.currentCode[0] ? app.coverProg.currentCode : "----", cur, tot);
            c.DrawText(84, 70, codeLine, t.sky, 1);

            char statLine[36];
            std::snprintf(statLine, sizeof(statLine), "Saved: %d   Missing: %d", dl, nf);
            c.DrawText(84, 86, statLine, t.emerald, 1);

            DrawProgressBar(c, 18, 114, 220, 14, static_cast<uint64_t>(cur), static_cast<uint64_t>(tot),
                            t.sky, t, app.otaAnimTick);

            c.DrawTextCentered(128, 138,
                               app.coverProg.cancelRequested ? "Stopping after current cover..." : "Press B to Cancel (saved covers kept)",
                               app.coverProg.cancelRequested ? t.rose : t.textSubtle, 1);
            return;
        }

        // Active OTA download progress card
        if (app.otaBusy)
        {
            c.DrawRoundedRect(12, 34, 232, 124, 10, t.card, t.sky);
            c.BlitSprite16(120, 44, SpriteId::Download, t);
            c.DrawTextCentered(128, 68, app.otaProg.phase, t.text, 1);

            uint64_t dl  = app.otaProg.downloaded;
            uint64_t tot = app.otaProg.total;
            uint32_t spdVal = app.otaProg.speedBps;

            DrawProgressBar(c, 26, 88, 204, 14, dl, tot, t.sky, t, app.otaAnimTick);

            char stats[64];
            if (tot > 0)
            {
                int pct = static_cast<int>((std::min(dl, tot) * 100ULL) / tot);
                std::snprintf(stats, sizeof(stats), "%d%%  (%s / %s)", pct,
                              FormatBytes(dl).c_str(),
                              FormatBytes(tot).c_str());
            }
            else if (dl > 0)
            {
                std::snprintf(stats, sizeof(stats), "Downloaded %s...",
                              FormatBytes(dl).c_str());
            }
            else
            {
                int sec = app.otaAnimTick / 60;
                std::snprintf(stats, sizeof(stats), "TLS 1.2 Handshake... (%ds)", sec);
            }
            c.DrawTextCentered(128, 110, stats, t.textMuted, 1);

            if (spdVal > 0)
            {
                std::string spd = FormatBytes(spdVal) + "/s";
                c.DrawTextCentered(128, 124, spd.c_str(), t.emerald, 1);
            }
            else
            {
                c.DrawTextCentered(128, 124, "NDS CRC-16 verified before install", t.textSubtle, 1);
            }

            c.DrawTextCentered(128, 142,
                               app.otaProg.cancelRequested ? "Cancelling transfer..." : "Press B to Cancel safely",
                               app.otaProg.cancelRequested ? t.rose : t.textSubtle, 1);
            return;
        }

        // Wi-Fi Scanner / Password Entry top screen
        if (app.mode == ScreenMode::WifiScan || app.mode == ScreenMode::WifiPassword)
        {
            c.DrawRoundedRect(10, 26, 236, 74, 8, t.card, t.sky);
            c.BlitSprite16(18, 34, SpriteId::Wifi, t);
            c.DrawText(40, 34, "Wi-Fi Setup (2.4GHz)", t.text, 1);

            char info[48];
            std::snprintf(info, sizeof(info), "Mode: %s   WFC Slots: %d",
                          app.wifi.IsDsiWifi() ? "DSi WPA2" : "DS WEP/Open",
                          app.wifi.GetWfcSlotCount());
            c.DrawText(40, 48, info, t.textMuted, 1);

            if (app.mode == ScreenMode::WifiScan)
            {
                char fnd[48];
                std::snprintf(fnd, sizeof(fnd), "Networks found: %d (auto-refresh)",
                              static_cast<int>(app.scannedAps.size()));
                c.DrawText(18, 68, fnd, t.sky, 1);
                c.DrawText(18, 82, "Password is saved to /_pico/wifi.txt", t.textSubtle, 1);
            }
            else
            {
                std::string netLine = "Network: " + app.targetAp.ssid;
                c.DrawTextClipped(18, 68, 220, netLine.c_str(), t.sky, 1);
                std::string secLine = std::string("Security: ") + SecurityLabel(app.targetAp.security) + "  |  START or OK to join";
                c.DrawTextClipped(18, 82, 220, secLine.c_str(), t.textMuted, 1);
            }

            c.DrawRoundedRect(10, 108, 236, 62, 8, t.card, t.cardBorder);
            if (app.mode == ScreenMode::WifiPassword)
            {
                c.DrawText(18, 116, "Wi-Fi Password:", t.textSubtle, 1);
                std::string shown = app.passInput + (((app.cursorBlink / 20) & 1) ? "_" : "");
                c.DrawRoundedRect(18, 130, 220, 24, 5, t.statusBar, t.sky);
                c.DrawTextClipped(24, 138, 208, shown.c_str(), t.text, 1);
            }
            else if (!app.scannedAps.empty() && app.apSel < static_cast<int>(app.scannedAps.size()))
            {
                const auto& ap = app.scannedAps[app.apSel];
                c.DrawTextClipped(18, 116, 220, ap.ssid.c_str(), t.text, 1);
                char det[64];
                std::snprintf(det, sizeof(det), "Security: %s   Ch: %u   Signal: %d",
                              SecurityLabel(ap.security), static_cast<unsigned>(ap.channel), ap.rssi);
                c.DrawTextClipped(18, 132, 220, det, t.textMuted, 1);
                c.DrawText(18, 148, ap.compatible ? "Compatible with this console" : "Unsupported (WPA1/TKIP or DS mode)",
                           ap.compatible ? t.emerald : t.rose, 1);
            }
            else
            {
                c.DrawTextCentered(128, 134, "Scanning nearby 2.4GHz networks...", t.textMuted, 1);
            }

            c.DrawTextCentered(128, 179,
                               app.mode == ScreenMode::WifiScan ? "A: Select   Y: Rescan   B: Back"
                                                                : "D-Pad+A: Type  Y:Shift  X:Del  START:OK",
                               t.textSubtle, 1);
            return;
        }

        // Offline SD Explorer top screen
        if (app.mode == ScreenMode::SdExplorer)
        {
            c.DrawRoundedRect(10, 24, 236, 24, 6, t.card, t.sky);
            c.BlitSprite16(16, 28, SpriteId::Folder, t);
            c.DrawTextClipped(36, 32, 130, app.expDir.c_str(), t.text, 1);
            if (app.expHasSpace)
            {
                std::string sp = "Free: " + FormatBytes(app.expFreeBytes);
                c.DrawTextRight(240, 32, sp.c_str(), t.emerald, 1);
            }
            else
            {
                c.DrawTextRight(240, 32, SdStorage::GetDrivePrefix().c_str(), t.textSubtle, 1);
            }

            c.DrawRoundedRect(10, 54, 236, 114, 8, t.card, t.cardBorder);
            if (app.expEntries.empty())
            {
                c.BlitSprite16(120, 80, SpriteId::Folder, t);
                c.DrawTextCentered(128, 104, "Folder is empty", t.textMuted, 1);
                c.DrawTextCentered(128, 120, "Press Y to jump or B to go up", t.textSubtle, 1);
            }
            else if (app.expSel < static_cast<int>(app.expEntries.size()))
            {
                const auto& e = app.expEntries[app.expSel];
                std::string rel = ExplorerEntryRelPath(app, app.expSel);
                bool prot = SdStorage::IsProtectedPath(rel);

                c.DrawRoundedRect(18, 62, 40, 40, 7, t.statusBar, prot ? t.gold : t.cardBorder);
                c.BlitSprite16(30, 74, ExplorerEntrySprite(e), t);

                c.DrawTextClipped(66, 65, 172, e.name.c_str(), t.text, 1);
                std::string kindLine = e.isDir ? "Folder (recursive delete supported)"
                                               : ("File  |  " + FormatBytes(e.size));
                c.DrawTextClipped(66, 79, 172, kindLine.c_str(), t.textMuted, 1);
                c.DrawText(66, 93, prot ? "Protected System Path" : "Safe to Delete (X)",
                           prot ? t.gold : t.sky, 1);

                c.DrawHLine(18, 108, 220, t.cardBorder);
                c.DrawText(20, 116, "Path:", t.textSubtle, 1);
                c.DrawTextClipped(56, 116, 180, rel.c_str(), t.textMuted, 1);

                char cntLine[48];
                std::snprintf(cntLine, sizeof(cntLine), "Item %d of %d   |   Drive: %s/",
                              app.expSel + 1, static_cast<int>(app.expEntries.size()),
                              SdStorage::GetDrivePrefix().c_str());
                c.DrawTextClipped(20, 132, 218, cntLine, t.textSubtle, 1);
                c.DrawTextClipped(20, 148, 218,
                                  prot ? "Cannot delete /, /roms, /_pico, tools or _picoboot"
                                       : "Works 100% offline — Y jumps between key folders",
                                  t.textSubtle, 1);
            }

            c.DrawTextCentered(128, 179, "A: Open   X: Delete   Y: Jump   B: Up/Back", t.textSubtle, 1);

            if (app.toastTimer > 0 && !app.toastText.empty())
            {
                int tw = std::min(238, c.MeasureText(app.toastText.c_str()) + 22);
                int tx = (kScreenW - tw) / 2;
                c.DrawRoundedRect(tx, 162, tw, 22, 6, t.statusBar, app.toastColor);
                c.DrawTextCentered(128, 169, app.toastText.c_str(), app.toastColor, 1);
            }
            return;
        }

        // Compact Wi-Fi status strip (always visible on Hub, Covers, and Wi-Fi Drop)
        uint16_t wfBorder = app.wifi.IsConnected() ? t.emerald
                          : (app.wifi.GetState() == WifiState::Failed ? t.rose : t.gold);
        c.DrawRoundedRect(10, 24, 236, 24, 6, t.card, wfBorder);
        c.BlitSprite16(16, 28, app.wifi.GetState() == WifiState::Failed ? SpriteId::Warn : SpriteId::Wifi, t);
        c.DrawTextClipped(36, 32, 166, app.wifi.GetStatusText().c_str(), t.text, 1);
        c.DrawTextRight(240, 32, app.wifi.IsDsiWifi() ? "DSi" : "DS", t.textSubtle, 1);

        if (app.mode == ScreenMode::Hub)
        {
            if (app.gridSel < static_cast<int>(app.pkgs.size()))
            {
                const auto& p = app.pkgs[app.gridSel];
                c.DrawRoundedRect(10, 54, 236, 114, 8, t.card, p.hasUpdate ? t.sky : t.cardBorder);

                c.DrawRoundedRect(18, 62, 40, 40, 7, t.statusBar, t.cardBorder);
                if (p.hasIcon)
                    c.BlitNdsIcon32(22, 66, p.iconTiles, p.iconPal);
                else
                    c.BlitSprite16(30, 74, PackageSprite(p.id), t);

                c.DrawTextClipped(66, 65, 172, p.name.c_str(), t.text, 1);
                c.DrawTextClipped(66, 79, 172, p.desc.c_str(), t.textMuted, 1);

                const char* badge = p.hasUpdate ? (p.installed ? "Update Available" : "Ready to Install") : "Up to Date";
                c.DrawText(66, 93, badge, p.hasUpdate ? t.sky : t.emerald, 1);

                c.DrawHLine(18, 108, 220, t.cardBorder);

                std::string instStr = p.installed ? (p.installedVersion.empty() ? "Installed" : p.installedVersion) : "Not installed";
                std::string latStr  = p.latestVersion.empty() ? (app.manifestLoaded ? "Latest" : "...") : p.latestVersion;

                c.DrawText(20, 116, "Local:", t.textSubtle, 1);
                c.DrawText(60, 116, instStr.c_str(), p.installed ? t.text : t.textMuted, 1);

                c.DrawText(136, 116, "Latest:", t.textSubtle, 1);
                c.DrawText(182, 116, latStr.c_str(), p.hasUpdate ? t.sky : t.emerald, 1);

                c.DrawText(20, 132, "Dest:", t.textSubtle, 1);
                c.DrawTextClipped(54, 132, 182, p.destRelPath.c_str(), t.textMuted, 1);

                uint32_t dispSize = p.expectedSize > 0 ? p.expectedSize : p.installedSize;
                std::string szLine = "Size: " + (dispSize > 0 ? FormatBytes(dispSize) : std::string("Auto")) + "  |  NDS CRC-16 Safe";
                c.DrawTextClipped(20, 148, 216, szLine.c_str(), t.textSubtle, 1);
            }
            else if (app.gridSel == 4)
            {
                // Tile 4: Built-in DS Box Art Downloader preview card
                uint16_t covBorder = (app.coversScanned && app.coverSum.missingCovers == 0) ? t.emerald : t.sky;
                c.DrawRoundedRect(10, 54, 236, 114, 8, t.card, covBorder);

                c.DrawRoundedRect(18, 62, 40, 40, 7, t.statusBar, t.cardBorder);
                c.BlitSprite16(30, 74, SpriteId::Cover, t);

                c.DrawText(66, 65, "DS Box Art Covers", t.text, 1);
                c.DrawTextClipped(66, 79, 172, "Built-in GameTDB cover downloader", t.textMuted, 1);

                if (app.coversScanned)
                {
                    char st[40];
                    std::snprintf(st, sizeof(st), "Have: %d   Missing: %d",
                                  app.coverSum.haveCovers, app.coverSum.missingCovers);
                    c.DrawText(66, 93, st, app.coverSum.missingCovers > 0 ? t.sky : t.emerald, 1);
                }
                else
                {
                    c.DrawText(66, 93, "Press A to scan /roms", t.sky, 1);
                }

                c.DrawHLine(18, 108, 220, t.cardBorder);
                c.DrawText(20, 116, "Matches 4-char GameID (even renamed)", t.textMuted, 1);
                c.DrawText(20, 132, "Saves 128x96 BMP -> /_pico/covers/nds/", t.textSubtle, 1);
                c.DrawText(20, 148, "Fast HTTPS Keep-Alive + Live Preview", t.textSubtle, 1);
            }
            else
            {
                // Tile 5: Browser Wi-Fi Drop preview card
                c.DrawRoundedRect(10, 54, 236, 114, 8, t.card, app.wifi.IsConnected() ? t.emerald : t.gold);

                c.DrawRoundedRect(18, 62, 40, 40, 7, t.statusBar, t.cardBorder);
                c.BlitSprite16(30, 74, SpriteId::Upload, t);

                c.DrawText(66, 65, "Browser Wi-Fi Drop", t.text, 1);
                c.DrawTextClipped(66, 79, 172, "Send ROMs & saves from Phone or PC", t.textMuted, 1);
                c.DrawText(66, 93, app.wifi.IsConnected() ? "Ready: http://dsy.local + QR" : "Needs Wi-Fi connection",
                           app.wifi.IsConnected() ? t.emerald : t.gold, 1);

                c.DrawHLine(18, 108, 220, t.cardBorder);
                c.DrawText(20, 116, "Address: http://dsy.local + QR Code", t.sky, 1);
                c.DrawText(20, 132, "Works in Safari, Chrome, Edge & Mobile", t.textMuted, 1);
                c.DrawText(20, 148, "Press A or R for instant Wi-Fi Drop", t.textSubtle, 1);
            }

            c.DrawTextCentered(128, 179, "A: Open/Update  Y: All  X: Wi-Fi  R: Drop", t.textSubtle, 1);
        }
        else if (app.mode == ScreenMode::Covers)
        {
            c.DrawRoundedRect(10, 54, 236, 114, 8, t.card, app.coverSum.missingCovers > 0 ? t.sky : t.emerald);

            c.DrawRoundedRect(18, 62, 57, 52, 5, t.statusBar, app.coverProg.hasPreview ? t.emerald : t.cardBorder);
            if (app.coverProg.hasPreview)
            {
                for (int ty = 0; ty < kCoverThumbH; ++ty)
                    for (int tx = 0; tx < kCoverThumbW; ++tx)
                        c.PutPixel(20 + tx, 64 + ty, app.coverProg.preview53x48[ty * kCoverThumbW + tx]);
            }
            else
            {
                c.BlitSprite16(38, 80, SpriteId::Cover, t);
            }

            c.DrawText(84, 64, "DS Box Art Downloader", t.text, 1);
            char fldLine[48];
            std::snprintf(fldLine, sizeof(fldLine), "Folder: %s (%d ROMs)",
                          app.coverSum.folder.c_str(), app.coverSum.totalRoms);
            c.DrawTextClipped(84, 78, 154, fldLine, t.textMuted, 1);

            char covLine[48];
            std::snprintf(covLine, sizeof(covLine), "Have: %d   Missing: %d",
                          app.coverSum.haveCovers, app.coverSum.missingCovers);
            c.DrawText(84, 94, covLine, app.coverSum.missingCovers > 0 ? t.sky : t.emerald, 1);

            c.DrawHLine(18, 120, 220, t.cardBorder);
            c.DrawText(18, 128, "Source: GameTDB (HTTPS Keep-Alive)", t.textMuted, 1);
            c.DrawText(18, 141, "Output: /_pico/covers/nds/<ID>.bmp", t.textSubtle, 1);
            c.DrawText(18, 153, "Format: 128x96 8bpp (106x96 art)", t.textSubtle, 1);

            c.DrawTextCentered(128, 179, "A: Missing   Y: All   X: Rescan   B: Back", t.textSubtle, 1);
        }
        else // ScreenMode::WifiDrop
        {
            bool running = app.server.IsRunning();
            c.DrawRoundedRect(10, 54, 236, 74, 8, t.card, running ? t.emerald : t.cardBorder);

            if (running && app.wifi.IsConnected())
            {
                c.BlitSprite16(17, 61, SpriteId::Upload, t);
                c.DrawText(36, 65, "Wi-Fi Drop Active", t.emerald, 1);

                c.DrawRoundedRect(17, 81, 154, 17, 4, t.statusBar, t.sky);
                c.DrawTextCentered(94, 86, "http://dsy.local", t.sky, 1);

                std::string ipUrl = "http://" + app.wifi.GetIpString();
                c.DrawRoundedRect(17, 102, 154, 17, 4, t.statusBar, t.cardBorder);
                c.DrawTextCentered(94, 107, ipUrl.c_str(), t.textMuted, 1);

                const int qrBoxX = 180;
                const int qrBoxY = 62;
                const int qrBoxS = 58;
                uint16_t qrWhite = Rgb555(255, 255, 255);
                uint16_t qrBlack = Rgb555(0, 0, 0);
                c.FillRect(qrBoxX, qrBoxY, qrBoxS, qrBoxS, qrWhite);
                if (app.dropQr.IsValid())
                {
                    for (int my = 0; my < QrCodeV2::kSize; ++my)
                    {
                        for (int mx = 0; mx < QrCodeV2::kSize; ++mx)
                        {
                            if (app.dropQr.GetModule(mx, my))
                                c.FillRect(qrBoxX + 4 + mx * 2, qrBoxY + 4 + my * 2, 2, 2, qrBlack);
                        }
                    }
                }
            }
            else
            {
                c.BlitSprite16(20, 64, SpriteId::Upload, t);
                c.DrawText(42, 64, "Browser Wi-Fi Drop", t.text, 1);
                c.DrawText(42, 77, IsWifiConnecting(app) ? "Waiting for Wi-Fi..." : "Server stopped", t.textMuted, 1);

                c.DrawRoundedRect(20, 96, 216, 24, 6, t.statusBar, t.cardBorder);
                c.DrawTextCentered(128, 104,
                                   app.wifi.IsConnected() ? "Press A for http://dsy.local + QR"
                                                          : (IsWifiConnecting(app) ? "Auto-starts when Wi-Fi connects" : "Press X for Wi-Fi Setup"),
                                   t.textMuted, 1);
            }

            c.DrawRoundedRect(10, 134, 236, 38, 8, t.card, app.dropProg.active ? t.sky : t.cardBorder);
            if (app.dropProg.active)
            {
                std::string title = (app.dropProg.isUpload ? "Receiving: " : "Sending: ") + app.dropProg.fileName;
                c.DrawTextClipped(18, 140, 220, title.c_str(), t.text, 1);
                DrawProgressBar(c, 18, 153, 220, 11, app.dropProg.doneBytes, app.dropProg.totalBytes, t.emerald, t);
            }
            else
            {
                c.DrawTextClipped(18, 142, 220, app.server.GetLastEvent().c_str(), t.textMuted, 1);
                char cnt[48];
                std::snprintf(cnt, sizeof(cnt), "Uploads: %lu   Downloads: %lu   Drive: %s/",
                              static_cast<unsigned long>(app.server.GetUploadCount()),
                              static_cast<unsigned long>(app.server.GetDownloadCount()),
                              SdStorage::GetDrivePrefix().c_str());
                c.DrawTextClipped(18, 156, 220, cnt, t.textSubtle, 1);
            }

            c.DrawTextCentered(128, 179, "A: Start/Stop   X: Wi-Fi   B: Back to Hub", t.textSubtle, 1);
        }

        if (app.toastTimer > 0 && !app.toastText.empty())
        {
            int tw = std::min(238, c.MeasureText(app.toastText.c_str()) + 22);
            int tx = (kScreenW - tw) / 2;
            c.DrawRoundedRect(tx, 162, tw, 22, 6, t.statusBar, app.toastColor);
            c.DrawTextCentered(128, 169, app.toastText.c_str(), app.toastColor, 1);
        }
    }

    // -------------------------------------------------------------------------
    // Touch + D-Pad Keyboard Definitions
    // -------------------------------------------------------------------------
    const char* kKbRow0[3] = { "1234567890", "!@#$%^&*()", "1234567890" };
    const char* kKbRow1[3] = { "qwertyuiop", "QWERTYUIOP", "-_=+[]{}\\|" };
    const char* kKbRow2[3] = { "asdfghjkl",  "ASDFGHJKL",  ";:'\",.<>?" };
    const char* kKbRow3[3] = { "zxcvbnm",    "ZXCVBNM",    "/~`!@#$" };

    int KbRowLen(int row)
    {
        switch (row)
        {
            case 0: return 10;
            case 1: return 10;
            case 2: return 9;
            case 3: return 9; // Shift + 7 chars + Del
            case 4: return 4; // Sym, Space, Clr, OK
            default: return 1;
        }
    }

    void DrawKeyboardScreen(Canvas& c, const AppState& app, const ThemePalette& t)
    {
        c.FillRect(0, 0, kScreenW, 24, t.statusBar);
        c.DrawHLine(0, 24, kScreenW, t.cardBorder);
        char title[36];
        std::snprintf(title, sizeof(title), "Password (%d)", static_cast<int>(app.passInput.size()));
        c.DrawText(10, 8, title, t.text, 1);
        c.DrawRoundedRect(194, 4, 54, 16, 4, t.pill, t.cardBorder);
        c.DrawTextCentered(221, 8, "Cancel", t.text, 1);

        c.DrawRoundedRect(8, 28, 240, 20, 5, t.statusBar, t.sky);
        std::string preview = app.passInput + (((app.cursorBlink / 20) & 1) ? "_" : "");
        c.DrawTextClipped(14, 34, 228, preview.c_str(), t.text, 1);

        int pg = app.kbPage;
        auto drawKey = [&](int row, int col, int x, int y, int w, int h, const char* lbl,
                           uint16_t fill, uint16_t border, uint16_t txt) {
            bool sel = (app.kbRow == row && app.kbCol == col);
            uint16_t f = sel ? t.cardSelected : fill;
            uint16_t b = sel ? t.cardBorderSelected : border;
            uint16_t tc = sel ? t.text : txt;
            if (row == 4 && col == 3)
            {
                f = t.emerald;
                b = sel ? t.cardBorderSelected : t.emerald;
                tc = t.accentText;
            }
            c.DrawRoundedRect(x, y, w, h, 4, f, b);
            if (sel)
                c.DrawRoundedRect(x + 1, y + 1, w - 2, h - 2, 3, f, t.cardBorderSelected);
            c.DrawTextCentered(x + w / 2, y + (h - 7) / 2, lbl, tc, 1);
        };

        for (int i = 0; i < 10; ++i)
        {
            char s[2] = { kKbRow0[pg][i], '\0' };
            drawKey(0, i, 3 + i * 25, 53, 23, 24, s, t.card, t.cardBorder, t.text);
        }
        for (int i = 0; i < 10; ++i)
        {
            char s[2] = { kKbRow1[pg][i], '\0' };
            drawKey(1, i, 3 + i * 25, 80, 23, 24, s, t.card, t.cardBorder, t.text);
        }
        for (int i = 0; i < 9; ++i)
        {
            char s[2] = { kKbRow2[pg][i], '\0' };
            drawKey(2, i, 15 + i * 25, 107, 23, 24, s, t.card, t.cardBorder, t.text);
        }
        bool shiftOn = (pg == 1);
        drawKey(3, 0, 3, 134, 36, 24, shiftOn ? "ABC" : "abc", shiftOn ? t.sky : t.pill, shiftOn ? t.sky : t.cardBorder,
                shiftOn ? t.accentText : t.text);
        for (int i = 0; i < 7; ++i)
        {
            char s[2] = { kKbRow3[pg][i], '\0' };
            drawKey(3, 1 + i, 42 + i * 24, 134, 22, 24, s, t.card, t.cardBorder, t.text);
        }
        drawKey(3, 8, 212, 134, 41, 24, "Del", t.pill, t.cardBorder, t.rose);

        bool symOn = (pg == 2);
        drawKey(4, 0, 4,   162, 42, 24, symOn ? "abc" : "#+=", symOn ? t.sky : t.pill, symOn ? t.sky : t.cardBorder,
                symOn ? t.accentText : t.text);
        drawKey(4, 1, 50,  162, 96, 24, "Space", t.card, t.cardBorder, t.textMuted);
        drawKey(4, 2, 150, 162, 42, 24, "Clr", t.pill, t.cardBorder, t.textMuted);
        drawKey(4, 3, 196, 162, 56, 24, "OK", t.emerald, t.emerald, t.accentText);
    }

    // -------------------------------------------------------------------------
    // Bottom Screen Rendering
    // -------------------------------------------------------------------------
    void DrawMenuOverlay(Canvas& c, const AppState& app, const ThemePalette& t)
    {
        c.DrawRoundedRect(18, 14, 220, 164, 10, t.statusBar, t.cardBorderSelected);
        c.DrawText(30, 22, "Menu", t.text, 1);
        c.DrawTextRight(226, 22, "B: Close", t.textSubtle, 1);
        c.DrawHLine(28, 34, 200, t.cardBorder);

        const char* labels[5] = {
            "Appearance",
            "SD Explorer",
            "Wi-Fi Setup",
            "Check Updates",
            "Exit to Launcher"
        };
        const char* values[5] = {
            app.darkTheme ? "DS Dark" : "DS Light",
            "Offline",
            "Scan AP",
            "Refresh",
            "Quit"
        };

        for (int i = 0; i < 5; ++i)
        {
            int y = 41 + i * 26;
            bool sel = (i == app.menuSel);
            c.DrawRoundedRect(28, y, 200, 22, 5, sel ? t.cardSelected : t.card,
                              sel ? t.cardBorderSelected : t.cardBorder);
            uint16_t lcol = (i == 4) ? t.rose : t.text;
            uint16_t vcol = (i == 4) ? t.rose : (i == 1 ? t.sky : t.textMuted);
            c.DrawText(36, y + 7, labels[i], lcol, 1);
            c.DrawTextRight(220, y + 7, values[i], vcol, 1);
        }
    }

    void DrawBottomScreen(Canvas& c, const AppState& app)
    {
        const auto& t = ActiveTheme(app);
        c.Clear(t.bg);

        if (app.mode == ScreenMode::WifiPassword)
        {
            DrawKeyboardScreen(c, app, t);
            return;
        }

        if (app.mode == ScreenMode::WifiScan)
        {
            c.FillRect(0, 0, kScreenW, 24, t.statusBar);
            c.DrawHLine(0, 24, kScreenW, t.cardBorder);
            c.DrawText(10, 8, "Select Wi-Fi Network", t.text, 1);
            c.DrawRoundedRect(194, 4, 54, 16, 4, t.pill, t.cardBorder);
            c.DrawTextCentered(221, 8, "B: Back", t.text, 1);

            if (app.scannedAps.empty())
            {
                c.DrawRoundedRect(20, 64, 216, 54, 8, t.card, t.cardBorder);
                c.DrawTextCentered(128, 82, "Scanning 2.4GHz Wi-Fi...", t.text, 1);
                c.DrawTextCentered(128, 98, "Make sure Wi-Fi is ON (2.4GHz)", t.textMuted, 1);
            }
            else
            {
                const int visible = 4;
                for (int i = 0; i < visible; ++i)
                {
                    int idx = app.apScroll + i;
                    if (idx >= static_cast<int>(app.scannedAps.size())) break;
                    const auto& ap = app.scannedAps[idx];
                    int y = 30 + i * 32;
                    bool sel = (idx == app.apSel);
                    c.DrawRoundedRect(8, y, 240, 28, 6, sel ? t.cardSelected : t.card,
                                      sel ? t.cardBorderSelected : t.cardBorder);
                    c.DrawTextClipped(16, y + 10, 152, ap.ssid.c_str(), ap.compatible ? t.text : t.textSubtle, 1);

                    uint16_t secCol = (ap.security == 0) ? t.emerald
                                    : (ap.security == 3 ? t.sky : (ap.security == 1 ? t.gold : t.rose));
                    c.DrawTextRight(240, y + 10, SecurityLabel(ap.security), secCol, 1);
                }
            }

            c.DrawRoundedRect(8, 163, 116, 23, 6, t.cardSelected, t.cardBorderSelected);
            c.DrawTextCentered(66, 171, "A: Connect", t.text, 1);
            c.DrawRoundedRect(132, 163, 116, 23, 6, t.card, t.cardBorder);
            c.DrawTextCentered(190, 171, "Y: Rescan", t.textMuted, 1);
            return;
        }

        // Busy modal overlay (OTA, Cover Download, or Async ROM Scan)
        if (app.otaBusy || app.coverBusy || app.coverScanBusy)
        {
            c.FillRect(0, 0, kScreenW, 25, t.statusBar);
            c.DrawHLine(0, 25, kScreenW, t.cardBorder);
            c.DrawText(10, 9, app.coverScanBusy ? "DS Box Art Covers" : (app.coverBusy ? "Downloading Covers" : "DS Y Updater"), t.text, 1);

            c.DrawRoundedRect(24, 62, 208, 66, 8, t.card, t.cardBorder);
            const char* busyMsg = app.coverScanBusy ? "Scanning /roms folder..."
                                : (app.coverBusy ? "Downloading covers..." : "Transfer in progress...");
            c.DrawTextCentered(128, 76, busyMsg, t.text, 1);
            c.DrawTextCentered(128, 92, app.coverScanBusy ? "Reading DS GameIDs..." : "Do not power off your console.", t.textMuted, 1);

            c.DrawRoundedRect(76, 108, 104, 16, 4, t.statusBar, t.rose);
            c.DrawTextCentered(128, 112, "B: Cancel", t.rose, 1);
            return;
        }

        if (app.mode == ScreenMode::Hub)
        {
            // Minimalist Top Bar: Interactive Wi-Fi Status Pill + Menu button
            c.FillRect(0, 0, kScreenW, 25, t.statusBar);
            c.DrawHLine(0, 25, kScreenW, t.cardBorder);

            bool wfOk = app.wifi.IsConnected();
            bool wfConn = IsWifiConnecting(app);
            uint16_t wfDot = wfOk ? t.emerald : (wfConn ? t.gold : t.rose);
            uint16_t wfBorder = wfOk ? t.emerald : (wfConn ? t.cardBorder : t.gold);
            uint16_t wfFill = (!wfOk && !wfConn) ? t.cardSelected : t.card;

            c.DrawRoundedRect(6, 4, 186, 17, 5, wfFill, wfBorder);
            c.DrawRoundedFill(12, 9, 6, 6, 2, wfDot);

            std::string wfLabel;
            if (wfOk)
            {
                const std::string& ssid = app.wifi.GetConnectedSsid();
                wfLabel = "Wi-Fi: " + (ssid.empty() ? app.wifi.GetIpString() : ssid);
            }
            else if (wfConn)
            {
                wfLabel = app.wifi.GetStatusText();
            }
            else
            {
                wfLabel = "Wi-Fi Setup (Tap / X)";
            }
            c.DrawTextClipped(22, 9, 165, wfLabel.c_str(), wfOk ? t.text : t.gold, 1);

            c.DrawRoundedRect(198, 4, 52, 17, 5, t.pill, t.cardBorder);
            c.DrawTextCentered(224, 9, "Menu", t.text, 1);

            // Unified 3x2 Hub Icon Grid:
            // Row 0: Launcher, Checkpoint, Updater
            // Row 1: PKLab,    Covers,     Wi-Fi Drop
            const int tileW = 74;
            const int tileH = 58;
            const int gapX = 6;
            const int gapY = 6;
            const int startX = 11;
            const int startY = 32;

            for (int i = 0; i < 6; ++i)
            {
                int col = i % 3;
                int row = i / 3;
                int x = startX + col * (tileW + gapX);
                int y = startY + row * (tileH + gapY);
                bool sel = (i == app.gridSel);

                if (i < static_cast<int>(app.pkgs.size()))
                {
                    const auto& p = app.pkgs[i];
                    uint16_t border = sel ? t.cardBorderSelected : (p.hasUpdate ? t.sky : t.cardBorder);
                    c.DrawRoundedRect(x, y, tileW, tileH, 8, sel ? t.cardSelected : t.card, border);
                    if (sel)
                        c.DrawRoundedRect(x + 1, y + 1, tileW - 2, tileH - 2, 7, t.cardSelected, t.cardBorderSelected);

                    if (p.hasIcon)
                        c.BlitNdsIcon32(x + (tileW - 32) / 2, y + 6, p.iconTiles, p.iconPal);
                    else
                        c.BlitSprite16(x + (tileW - 16) / 2, y + 14, PackageSprite(p.id), t);

                    c.DrawTextCentered(x + tileW / 2, y + 43, p.shortName.c_str(), sel ? t.text : t.textMuted, 1);

                    uint16_t pipCol = !p.installed ? t.gold : (p.hasUpdate ? t.sky : t.emerald);
                    c.FillRect(x + tileW - 9, y + 5, 5, 5, pipCol);
                }
                else if (i == 4)
                {
                    // Tile 4: Built-in DS Box Art Covers
                    uint16_t pipCol = (app.coversScanned && app.coverSum.missingCovers == 0) ? t.emerald : t.sky;
                    uint16_t border = sel ? t.cardBorderSelected : t.cardBorder;
                    c.DrawRoundedRect(x, y, tileW, tileH, 8, sel ? t.cardSelected : t.card, border);
                    if (sel)
                        c.DrawRoundedRect(x + 1, y + 1, tileW - 2, tileH - 2, 7, t.cardSelected, t.cardBorderSelected);

                    c.BlitSprite16(x + (tileW - 16) / 2, y + 14, SpriteId::Cover, t);
                    c.DrawTextCentered(x + tileW / 2, y + 43, "Covers", sel ? t.text : t.textMuted, 1);
                    c.FillRect(x + tileW - 9, y + 5, 5, 5, pipCol);
                }
                else
                {
                    // Tile 5: Browser Wi-Fi Drop (http://dsy.local + QR)
                    uint16_t pipCol = app.wifi.IsConnected() ? t.emerald : t.gold;
                    uint16_t border = sel ? t.cardBorderSelected : t.cardBorder;
                    c.DrawRoundedRect(x, y, tileW, tileH, 8, sel ? t.cardSelected : t.card, border);
                    if (sel)
                        c.DrawRoundedRect(x + 1, y + 1, tileW - 2, tileH - 2, 7, t.cardSelected, t.cardBorderSelected);

                    c.BlitSprite16(x + (tileW - 16) / 2, y + 14, SpriteId::Upload, t);
                    c.DrawTextCentered(x + tileW / 2, y + 43, "Wi-Fi Drop", sel ? t.text : t.textMuted, 1);
                    c.FillRect(x + tileW - 9, y + 5, 5, 5, pipCol);
                }
            }

            // Bottom Action Bar
            int updCount = CountAvailableUpdates(app);
            bool canNet = app.wifi.IsConnected() && app.fatOk;

            if (app.gridSel == 4)
            {
                c.DrawRoundedRect(8, 162, 116, 24, 6, t.sky, t.sky);
                c.DrawTextCentered(66, 170, "A: Open Covers", t.accentText, 1);
            }
            else if (app.gridSel == 5)
            {
                uint16_t dFill = canNet ? t.emerald : t.gold;
                c.DrawRoundedRect(8, 162, 116, 24, 6, dFill, dFill);
                c.DrawTextCentered(66, 170, canNet ? "A: Wi-Fi Drop" : "A: Wi-Fi Setup", t.accentText, 1);
            }
            else
            {
                const char* primaryLbl = "A: Reinstall";
                if (app.gridSel < static_cast<int>(app.pkgs.size()))
                {
                    if (!app.pkgs[app.gridSel].installed) primaryLbl = "A: Install";
                    else if (app.pkgs[app.gridSel].hasUpdate) primaryLbl = "A: Update";
                }
                c.DrawRoundedRect(8, 162, 116, 24, 6, canNet ? t.cardSelected : t.card,
                                  canNet ? t.cardBorderSelected : t.cardBorder);
                c.DrawTextCentered(66, 170, primaryLbl, canNet ? t.text : t.textSubtle, 1);
            }

            if (!canNet)
            {
                c.DrawRoundedRect(132, 162, 116, 24, 6, t.gold, t.gold);
                c.DrawTextCentered(190, 170, "Y: Wi-Fi Setup", t.accentText, 1);
            }
            else
            {
                char allLbl[24];
                if (updCount > 0) std::snprintf(allLbl, sizeof(allLbl), "Y: Update (%d)", updCount);
                else              std::snprintf(allLbl, sizeof(allLbl), "Y: Refresh");

                bool hiAll = updCount > 0;
                c.DrawRoundedRect(132, 162, 116, 24, 6, hiAll ? t.sky : t.card,
                                  hiAll ? t.sky : t.cardBorder);
                c.DrawTextCentered(190, 170, allLbl, hiAll ? t.accentText : t.text, 1);
            }
        }
        else if (app.mode == ScreenMode::Covers)
        {
            c.FillRect(0, 0, kScreenW, 24, t.statusBar);
            c.DrawHLine(0, 24, kScreenW, t.cardBorder);
            c.DrawText(10, 8, "DS Box Art Covers", t.text, 1);
            c.DrawRoundedRect(194, 4, 54, 16, 4, t.pill, t.cardBorder);
            c.DrawTextCentered(221, 8, "B: Back", t.text, 1);

            bool canNet = app.wifi.IsConnected() && app.fatOk;
            int miss = app.coverSum.missingCovers;

            char missBtn[40];
            if (!canNet)
                std::snprintf(missBtn, sizeof(missBtn), "Open Wi-Fi Setup First");
            else if (app.coverSum.totalRoms == 0)
                std::snprintf(missBtn, sizeof(missBtn), "No Retail .nds Found");
            else if (miss > 0)
                std::snprintf(missBtn, sizeof(missBtn), "A: Download Missing (%d)", miss);
            else
                std::snprintf(missBtn, sizeof(missBtn), "All %d Covers Installed!", app.coverSum.totalRoms);

            uint16_t pFill = !canNet ? t.gold : (miss > 0 ? t.sky : t.emerald);
            c.DrawRoundedRect(18, 34, 220, 32, 8, pFill, pFill);
            c.DrawTextCentered(128, 46, missBtn, t.accentText, 1);

            c.DrawRoundedRect(18, 72, 220, 26, 7, t.card, canNet ? t.cardBorderSelected : t.cardBorder);
            c.DrawTextCentered(128, 81, "Y: Redownload All Covers", canNet ? t.text : t.textSubtle, 1);

            c.DrawRoundedRect(18, 104, 220, 24, 7, t.card, t.cardBorder);
            c.DrawTextCentered(128, 112, "X: Rescan /roms Folder", t.textMuted, 1);

            c.DrawRoundedRect(18, 134, 220, 48, 8, t.card, t.cardBorder);
            c.DrawText(28, 143, "Matches GameID (works if renamed!)", t.textMuted, 1);
            c.DrawText(28, 156, "256-color Median-Cut BMP (106x96)", t.textMuted, 1);
            c.DrawText(28, 169, "Saved in /_pico/covers/nds/<ID>.bmp", t.textSubtle, 1);
        }
        else if (app.mode == ScreenMode::SdExplorer)
        {
            c.FillRect(0, 0, kScreenW, 24, t.statusBar);
            c.DrawHLine(0, 24, kScreenW, t.cardBorder);
            std::string hdr = "SD: " + app.expDir;
            c.DrawTextClipped(8, 8, 180, hdr.c_str(), t.text, 1);
            c.DrawRoundedRect(194, 4, 54, 16, 4, t.pill, t.cardBorder);
            c.DrawTextCentered(221, 8, "B: Back", t.text, 1);

            if (app.expEntries.empty())
            {
                c.DrawRoundedRect(20, 62, 216, 54, 8, t.card, t.cardBorder);
                c.DrawTextCentered(128, 79, "Empty folder", t.text, 1);
                c.DrawTextCentered(128, 95, "Tap Y: Jump or B: Back", t.textMuted, 1);
            }
            else
            {
                const int visible = 5;
                int total = static_cast<int>(app.expEntries.size());
                for (int i = 0; i < visible; ++i)
                {
                    int idx = app.expScroll + i;
                    if (idx >= total) break;
                    const auto& e = app.expEntries[idx];
                    int y = 29 + i * 26;
                    bool sel = (idx == app.expSel);
                    c.DrawRoundedRect(8, y, 236, 23, 5, sel ? t.cardSelected : t.card,
                                      sel ? t.cardBorderSelected : t.cardBorder);

                    std::string label = e.isDir ? ("[" + e.name + "]") : e.name;
                    c.DrawTextClipped(14, y + 8, 166, label.c_str(),
                                      e.isDir ? t.sky : (sel ? t.text : t.textMuted), 1);

                    std::string rightTxt = e.isDir ? "DIR" : FormatBytes(e.size);
                    c.DrawTextRight(238, y + 8, rightTxt.c_str(), e.isDir ? t.sky : t.textSubtle, 1);
                }

                if (total > visible)
                {
                    int trackY = 29;
                    int trackH = visible * 26 - 3;
                    int thumbH = std::max(14, (trackH * visible) / total);
                    int thumbY = trackY + ((trackH - thumbH) * app.expScroll) / std::max(1, total - visible);
                    c.FillRect(248, trackY, 3, trackH, t.statusBar);
                    c.FillRect(248, thumbY, 3, thumbH, t.sky);
                }
            }

            // Bottom action bar
            bool hasItem = !app.expEntries.empty() && app.expSel < static_cast<int>(app.expEntries.size());
            bool isDirSel = hasItem && app.expEntries[app.expSel].isDir;
            bool canDel = hasItem && !SdStorage::IsProtectedPath(ExplorerEntryRelPath(app, app.expSel));

            c.DrawRoundedRect(8, 162, 74, 24, 6, isDirSel ? t.cardSelected : t.card,
                              isDirSel ? t.cardBorderSelected : t.cardBorder);
            c.DrawTextCentered(45, 170, isDirSel ? "A: Open" : "A: Up", isDirSel ? t.text : t.textSubtle, 1);

            c.DrawRoundedRect(88, 162, 80, 24, 6, t.card, t.sky);
            c.DrawTextCentered(128, 170, "Y: Jump", t.sky, 1);

            c.DrawRoundedRect(174, 162, 74, 24, 6, t.card, canDel ? t.rose : t.cardBorder);
            c.DrawTextCentered(211, 170, "X: Delete", canDel ? t.rose : t.textSubtle, 1);

            // Safe Delete Confirmation Modal (defaults to Cancel!)
            if (app.expConfirmOpen && hasItem)
            {
                const auto& e = app.expEntries[app.expSel];
                std::string rel = ExplorerEntryRelPath(app, app.expSel);
                c.DrawRoundedRect(16, 40, 224, 112, 10, t.statusBar, t.rose);
                c.DrawTextCentered(128, 50, e.isDir ? "Delete Folder & Contents?" : "Delete File?", t.rose, 1);
                c.DrawHLine(26, 63, 204, t.cardBorder);
                c.DrawTextClipped(26, 72, 204, rel.c_str(), t.text, 1);
                c.DrawTextCentered(128, 90, "This cannot be undone.", t.textMuted, 1);

                bool cSel = (app.expConfirmSel == 0);
                bool dSel = (app.expConfirmSel == 1);
                c.DrawRoundedRect(26, 116, 94, 24, 6, cSel ? t.cardSelected : t.card,
                                  cSel ? t.cardBorderSelected : t.cardBorder);
                c.DrawTextCentered(73, 124, "Cancel", t.text, 1);

                c.DrawRoundedRect(136, 116, 94, 24, 6, dSel ? t.rose : t.card, t.rose);
                c.DrawTextCentered(183, 124, "Delete", dSel ? t.accentText : t.rose, 1);
            }
        }
        else // ScreenMode::WifiDrop
        {
            c.FillRect(0, 0, kScreenW, 24, t.statusBar);
            c.DrawHLine(0, 24, kScreenW, t.cardBorder);
            c.DrawText(10, 8, "Browser Wi-Fi Drop", t.text, 1);
            c.DrawRoundedRect(194, 4, 54, 16, 4, t.pill, t.cardBorder);
            c.DrawTextCentered(221, 8, "B: Back", t.text, 1);

            bool running = app.server.IsRunning();
            bool canStart = app.wifi.IsConnected() && app.fatOk;

            uint16_t btnFill = running ? t.rose : (canStart ? t.emerald : t.gold);
            const char* btnLabel = running ? "A: Stop Wi-Fi Drop Server"
                                 : (canStart ? "A: Start Wi-Fi Drop Server" : "A: Open Wi-Fi Setup");

            c.DrawRoundedRect(24, 36, 208, 32, 8, btnFill, btnFill);
            c.DrawTextCentered(128, 48, btnLabel, t.accentText, 1);

            c.DrawRoundedRect(14, 78, 228, 76, 8, t.card, t.cardBorder);
            c.DrawText(24, 88,  "How to transfer files:", t.text, 1);
            c.DrawText(24, 103, "1. Join same Wi-Fi on Phone or PC", t.textMuted, 1);
            c.DrawText(24, 116, "2. Scan QR or open http://dsy.local", t.sky, 1);
            c.DrawText(24, 129, "3. Upload/Download ROMs & saves!", t.textMuted, 1);
            c.DrawText(24, 142, "No FTP app required.", t.emerald, 1);

            c.DrawTextCentered(128, 168, "Press X to change Wi-Fi   |   B: Hub", t.textSubtle, 1);
        }

        if (app.menuOpen)
        {
            DrawMenuOverlay(c, app, t);
        }
    }

    // -------------------------------------------------------------------------
    // Actions
    // -------------------------------------------------------------------------
    void StopDropServer(AppState& app)
    {
        if (app.server.IsRunning())
        {
            app.server.Stop();
            app.mdns.Stop();
        }
    }

    bool StartDropServer(AppState& app, bool showToast)
    {
        const auto& t = ActiveTheme(app);
        if (!app.wifi.IsConnected() || !app.fatOk) return false;
        if (app.server.IsRunning()) return true;

        if (app.server.Start(80))
        {
            app.mdns.Start("dsy.local", app.wifi.GetIpNetOrder());
            std::string ipUrl = "http://" + app.wifi.GetIpString();
            if (ipUrl != app.dropQrUrl)
            {
                app.dropQr.Encode(ipUrl.c_str());
                app.dropQrUrl = ipUrl;
            }
            app.dropUserStopped = false;
            if (showToast)
                ShowToast(app, "Ready: http://dsy.local or scan QR", t.emerald, 200);
            return true;
        }
        if (showToast)
            ShowToast(app, "Could not start server", t.rose);
        return false;
    }

    void OpenWifiScanner(AppState& app, ScreenMode returnTo = ScreenMode::Hub)
    {
        StopDropServer(app);
        app.wifiReturnMode = returnTo;
        app.mode = ScreenMode::WifiScan;
        app.scannedAps.clear();
        app.apSel = 0;
        app.apScroll = 0;
        app.scanRefreshTick = 0;
        app.wifi.StartApScan();
    }

    struct OtaJobCtx
    {
        AppState* app = nullptr;
        int pkgIndex = -1; // -1 = FetchManifest, >= 0 = DownloadAndInstall(pkgIndex)
        bool ok = false;
        std::string err;
    };

    int OtaWorkerEntry(void* arg)
    {
        auto* ctx = static_cast<OtaJobCtx*>(arg);
        if (ctx->pkgIndex < 0)
            ctx->ok = OtaUpdater::FetchManifest(ctx->app->pkgs, ctx->app->otaProg, ctx->err);
        else
            ctx->ok = OtaUpdater::DownloadAndInstall(ctx->app->pkgs[ctx->pkgIndex], ctx->app->otaProg, ctx->err);
        return ctx->ok ? 0 : 1;
    }

    bool RunOtaJobOnWorker(AppState& app, int pkgIndex, Canvas& topC, Canvas& botC, std::string& outErr)
    {
        app.otaBusy = true;
        app.otaAnimTick = 0;
        app.otaProg.downloaded = 0;
        app.otaProg.total = 0;
        app.otaProg.speedBps = 0;
        app.otaProg.cancelRequested = false;
        app.otaProg.SetPhase(pkgIndex < 0 ? "Checking updates.json..." : "Connecting to GitHub...");

        OtaJobCtx ctx;
        ctx.app = &app;
        ctx.pkgIndex = pkgIndex;

        cothread_t tid = cothread_create_manual(OtaWorkerEntry, &ctx, gOtaWorkerStack, sizeof(gOtaWorkerStack), 0);
        if (tid < 0)
        {
            app.otaBusy = false;
            outErr = "Worker thread failed";
            return false;
        }

        while (!cothread_has_joined(tid))
        {
            ++app.otaAnimTick;
            DrawTopScreen(topC, app);
            DrawBottomScreen(botC, app);
            FlushScreens();

            scanKeys();
            uint32_t down = keysDown();
            bool cancelTap = false;
            if (down & KEY_TOUCH)
            {
                touchPosition tp{};
                touchRead(&tp);
                if (Rect{70, 102, 116, 26}.Contains(tp.px, tp.py)) cancelTap = true;
            }
            if ((down & KEY_B) || cancelTap)
            {
                app.otaProg.cancelRequested = true;
            }
        }

        cothread_delete(tid);
        app.otaBusy = false;
        outErr = ctx.err;
        return ctx.ok;
    }

    void RunCheckUpdates(AppState& app, Canvas& topC, Canvas& botC, bool quietIfUpToDate)
    {
        const auto& t = ActiveTheme(app);
        if (!app.wifi.IsConnected())
        {
            ShowToast(app, "Open Wi-Fi Setup to connect!", t.gold);
            return;
        }
        StopDropServer(app);

        std::string err;
        bool ok = RunOtaJobOnWorker(app, -1, topC, botC, err);

        if (ok)
        {
            app.manifestLoaded = true;
            int cnt = CountAvailableUpdates(app);
            if (cnt > 0)
            {
                char msg[40];
                std::snprintf(msg, sizeof(msg), "%d update%s available!", cnt, cnt == 1 ? "" : "s");
                ShowToast(app, msg, t.sky);
            }
            else if (!quietIfUpToDate)
            {
                ShowToast(app, "Everything is up to date!", t.emerald);
            }
        }
        else
        {
            ShowToast(app, err, t.rose);
        }
    }

    void RunInstallPackage(AppState& app, int idx, Canvas& topC, Canvas& botC)
    {
        const auto& t = ActiveTheme(app);
        if (idx < 0 || idx >= static_cast<int>(app.pkgs.size())) return;
        if (!app.wifi.IsConnected())
        {
            OpenWifiScanner(app, ScreenMode::Hub);
            return;
        }
        StopDropServer(app);

        std::string err;
        bool ok = RunOtaJobOnWorker(app, idx, topC, botC, err);

        if (ok)
            ShowToast(app, "Installed " + app.pkgs[idx].name + "!", t.emerald);
        else
            ShowToast(app, err, t.rose);
    }

    void RunUpdateAll(AppState& app, Canvas& topC, Canvas& botC)
    {
        const auto& t = ActiveTheme(app);
        if (!app.wifi.IsConnected())
        {
            OpenWifiScanner(app, ScreenMode::Hub);
            return;
        }
        int totalUpd = CountAvailableUpdates(app);
        if (totalUpd == 0)
        {
            RunCheckUpdates(app, topC, botC, false);
            return;
        }

        StopDropServer(app);
        int okCount = 0;
        std::string lastErr;
        for (size_t i = 0; i < app.pkgs.size(); ++i)
        {
            if (!app.pkgs[i].hasUpdate) continue;
            app.gridSel = static_cast<int>(i);
            std::string err;
            bool ok = RunOtaJobOnWorker(app, static_cast<int>(i), topC, botC, err);
            if (ok) ++okCount;
            else { lastErr = err; break; }
        }

        if (lastErr.empty())
        {
            char msg[40];
            std::snprintf(msg, sizeof(msg), "Updated %d app%s cleanly!", okCount, okCount == 1 ? "" : "s");
            ShowToast(app, msg, t.emerald);
        }
        else
        {
            ShowToast(app, lastErr, t.rose);
        }
    }

    struct CoverScanCtx
    {
        AppState* app = nullptr;
        CoverScanSummary summary;
    };

    int CoverScanWorkerEntry(void* arg)
    {
        auto* ctx = static_cast<CoverScanCtx*>(arg);
        ctx->summary = CoverDownloader::ScanRoms(ctx->app->coverItems, &ctx->app->coverScanProg);
        return 0;
    }

    void RunScanCoversAsync(AppState& app, bool force, Canvas& topC, Canvas& botC)
    {
        if (!app.fatOk) return;
        if (app.coversScanned && !force) return;

        app.coverScanBusy = true;
        app.otaAnimTick = 0;
        app.coverScanProg.scannedFiles = 0;
        app.coverScanProg.retailFound = 0;
        app.coverScanProg.cancelRequested = false;

        CoverScanCtx ctx;
        ctx.app = &app;

        cothread_t tid = cothread_create_manual(CoverScanWorkerEntry, &ctx, gOtaWorkerStack, sizeof(gOtaWorkerStack), 0);
        if (tid < 0)
        {
            // Fallback synchronous scan only if thread creation somehow failed
            app.coverSum = CoverDownloader::ScanRoms(app.coverItems, nullptr);
            app.coversScanned = true;
            app.coverScanBusy = false;
            return;
        }

        while (!cothread_has_joined(tid))
        {
            ++app.otaAnimTick;
            DrawTopScreen(topC, app);
            DrawBottomScreen(botC, app);
            FlushScreens();

            scanKeys();
            uint32_t down = keysDown();
            bool cancelTap = false;
            if (down & KEY_TOUCH)
            {
                touchPosition tp{};
                touchRead(&tp);
                if (Rect{70, 102, 116, 26}.Contains(tp.px, tp.py)) cancelTap = true;
            }
            if ((down & KEY_B) || cancelTap)
            {
                app.coverScanProg.cancelRequested = true;
            }
        }

        cothread_delete(tid);
        app.coverScanBusy = false;

        if (app.coverScanProg.cancelRequested)
        {
            app.coversScanned = false;
            ShowToast(app, "Scan cancelled", ActiveTheme(app).textMuted);
        }
        else
        {
            app.coverSum = ctx.summary;
            app.coversScanned = true;
        }
    }

    void OpenCoversScreen(AppState& app, Canvas& topC, Canvas& botC)
    {
        StopDropServer(app);
        app.mode = ScreenMode::Covers;
        if (!app.coversScanned)
        {
            RunScanCoversAsync(app, false, topC, botC);
            if (!app.coversScanned) app.mode = ScreenMode::Hub;
        }
    }

    void OpenWifiDropScreen(AppState& app)
    {
        if (!app.wifi.IsConnected() && !IsWifiConnecting(app))
        {
            OpenWifiScanner(app, ScreenMode::WifiDrop);
            return;
        }
        app.mode = ScreenMode::WifiDrop;
        app.dropUserStopped = false;
        if (app.wifi.IsConnected())
            StartDropServer(app, true);
    }

    struct CoverJobCtx
    {
        AppState* app = nullptr;
        bool redownloadAll = false;
        bool ok = false;
        std::string err;
    };

    int CoverWorkerEntry(void* arg)
    {
        auto* ctx = static_cast<CoverJobCtx*>(arg);
        ctx->ok = CoverDownloader::DownloadCovers(
            ctx->app->coverItems, ctx->redownloadAll, ctx->app->coverProg, ctx->err);
        return ctx->ok ? 0 : 1;
    }

    void RunDownloadCovers(AppState& app, bool redownloadAll, Canvas& topC, Canvas& botC)
    {
        const auto& t = ActiveTheme(app);
        if (!app.wifi.IsConnected())
        {
            OpenWifiScanner(app, ScreenMode::Covers);
            return;
        }
        if (!app.coversScanned)
            RunScanCoversAsync(app, false, topC, botC);
        if (!app.coversScanned) return; // scan was cancelled

        if (app.coverSum.totalRoms == 0)
        {
            ShowToast(app, "No retail .nds in " + app.coverSum.folder, t.rose);
            return;
        }
        if (!redownloadAll && app.coverSum.missingCovers == 0)
        {
            ShowToast(app, "All covers already installed!", t.emerald);
            return;
        }

        StopDropServer(app);

        app.coverBusy = true;
        app.otaAnimTick = 0;
        app.coverProg.cancelRequested = false;
        app.coverProg.current = 0;
        app.coverProg.total = redownloadAll ? app.coverSum.totalRoms : app.coverSum.missingCovers;
        app.coverProg.downloaded = 0;
        app.coverProg.notFound = 0;
        app.coverProg.SetGame("Connecting GameTDB...", "----");

        CoverJobCtx ctx;
        ctx.app = &app;
        ctx.redownloadAll = redownloadAll;

        cothread_t tid = cothread_create_manual(CoverWorkerEntry, &ctx, gOtaWorkerStack, sizeof(gOtaWorkerStack), 0);
        if (tid < 0)
        {
            app.coverBusy = false;
            ShowToast(app, "Worker thread failed", t.rose);
            return;
        }

        while (!cothread_has_joined(tid))
        {
            ++app.otaAnimTick;
            DrawTopScreen(topC, app);
            DrawBottomScreen(botC, app);
            FlushScreens();

            scanKeys();
            uint32_t down = keysDown();
            bool cancelTap = false;
            if (down & KEY_TOUCH)
            {
                touchPosition tp{};
                touchRead(&tp);
                if (Rect{70, 102, 116, 26}.Contains(tp.px, tp.py)) cancelTap = true;
            }
            if ((down & KEY_B) || cancelTap)
            {
                app.coverProg.cancelRequested = true;
            }
        }

        cothread_delete(tid);
        app.coverBusy = false;

        app.coverSum.haveCovers = 0;
        app.coverSum.missingCovers = 0;
        for (const auto& it : app.coverItems)
        {
            if (it.hasCover) ++app.coverSum.haveCovers;
            else ++app.coverSum.missingCovers;
        }

        if (ctx.ok)
        {
            char msg[48];
            std::snprintf(msg, sizeof(msg), "Covers: +%d saved (%d missing)",
                          static_cast<int>(app.coverProg.downloaded),
                          static_cast<int>(app.coverProg.notFound));
            ShowToast(app, msg, app.coverProg.downloaded > 0 ? t.emerald : t.gold, 220);
        }
        else
        {
            ShowToast(app, ctx.err, t.rose, 200);
        }
    }

    void ToggleDropServer(AppState& app)
    {
        const auto& t = ActiveTheme(app);
        if (app.server.IsRunning())
        {
            StopDropServer(app);
            app.dropUserStopped = true;
            ShowToast(app, "Wi-Fi Drop stopped", t.textMuted);
        }
        else
        {
            if (!app.wifi.IsConnected())
            {
                OpenWifiScanner(app, ScreenMode::WifiDrop);
                return;
            }
            StartDropServer(app, true);
        }
    }

    void LoadExplorerDir(AppState& app, const std::string& relDir)
    {
        app.expDir = relDir.empty() ? "/" : relDir;
        app.expEntries = SdStorage::ListDirectory(app.expDir);
        app.expSel = 0;
        app.expScroll = 0;
        app.expConfirmOpen = false;
        app.expConfirmSel = 0;
        app.expHasSpace = SdStorage::GetFreeSpace(app.expFreeBytes, app.expTotalBytes);
    }

    void OpenSdExplorer(AppState& app)
    {
        StopDropServer(app);
        app.mode = ScreenMode::SdExplorer;
        app.expJumpIdx = 0;
        if (SdStorage::DirExists(SdStorage::ResolvePath("/_pico/tools")))
            LoadExplorerDir(app, "/_pico/tools");
        else
            LoadExplorerDir(app, "/");
    }

    void ExplorerGoUpOrHub(AppState& app)
    {
        if (app.expDir == "/" || app.expDir.empty())
        {
            app.mode = ScreenMode::Hub;
            return;
        }
        size_t sl = app.expDir.find_last_of('/');
        std::string parent = (sl == std::string::npos || sl == 0) ? "/" : app.expDir.substr(0, sl);
        LoadExplorerDir(app, parent);
    }

    void ExplorerQuickJump(AppState& app)
    {
        static const char* kJumps[4] = { "/_pico/tools", "/_pico", "/roms", "/" };
        for (int tries = 0; tries < 4; ++tries)
        {
            app.expJumpIdx = (app.expJumpIdx + 1) % 4;
            const char* dst = kJumps[app.expJumpIdx];
            if (SdStorage::DirExists(SdStorage::ResolvePath(dst)))
            {
                LoadExplorerDir(app, dst);
                ShowToast(app, std::string("Opened ") + dst, ActiveTheme(app).sky, 110);
                return;
            }
        }
        LoadExplorerDir(app, "/");
    }

    void ActivateMenuRow(AppState& app, int row, Canvas& topC, Canvas& botC)
    {
        if (row == 0)
        {
            app.darkTheme = !app.darkTheme;
            ShowToast(app, app.darkTheme ? "Theme: DS Dark" : "Theme: DS Light", ActiveTheme(app).text);
        }
        else if (row == 1)
        {
            app.menuOpen = false;
            OpenSdExplorer(app);
        }
        else if (row == 2)
        {
            app.menuOpen = false;
            OpenWifiScanner(app, app.mode == ScreenMode::SdExplorer ? ScreenMode::Hub : app.mode);
        }
        else if (row == 3)
        {
            app.menuOpen = false;
            StopDropServer(app);
            app.mode = ScreenMode::Hub;
            RunCheckUpdates(app, topC, botC, false);
        }
        else if (row == 4)
        {
            app.running = false;
        }
    }

    void SubmitWifiPassword(AppState& app)
    {
        app.mode = app.wifiReturnMode;
        app.dropUserStopped = false;
        app.autoChecked = false;
        app.wifi.ConnectToScannedAp(app.targetAp.rawIndex, app.passInput, true);
        ShowToast(app, "Connecting to " + app.targetAp.ssid + "...", ActiveTheme(app).sky);
    }

    void ActivateKeyboardKey(AppState& app, int row, int col)
    {
        int pg = app.kbPage;
        auto pushChar = [&](char ch) {
            if (app.passInput.size() < 63) app.passInput.push_back(ch);
        };

        if (row == 0 && col >= 0 && col < 10)      pushChar(kKbRow0[pg][col]);
        else if (row == 1 && col >= 0 && col < 10) pushChar(kKbRow1[pg][col]);
        else if (row == 2 && col >= 0 && col < 9)  pushChar(kKbRow2[pg][col]);
        else if (row == 3)
        {
            if (col == 0)      app.kbPage = (app.kbPage == 1) ? 0 : 1;
            else if (col == 8) { if (!app.passInput.empty()) app.passInput.pop_back(); }
            else if (col >= 1 && col <= 7) pushChar(kKbRow3[pg][col - 1]);
        }
        else if (row == 4)
        {
            if (col == 0)      app.kbPage = (app.kbPage == 2) ? 0 : 2;
            else if (col == 1) pushChar(' ');
            else if (col == 2) app.passInput.clear();
            else if (col == 3) SubmitWifiPassword(app);
        }
    }

    void HandleKeyboardInput(AppState& app, uint32_t down, uint32_t rep, bool tapped, int tx, int ty)
    {
        if (down & KEY_B)
        {
            app.mode = ScreenMode::WifiScan;
            return;
        }
        if (down & KEY_START)
        {
            SubmitWifiPassword(app);
            return;
        }
        if (down & KEY_Y)
        {
            app.kbPage = (app.kbPage == 1) ? 0 : 1;
            return;
        }
        if (down & (KEY_L | KEY_R))
        {
            app.kbPage = (app.kbPage == 2) ? 0 : 2;
            return;
        }
        if ((rep & KEY_X) && !app.passInput.empty())
        {
            app.passInput.pop_back();
            return;
        }

        if (rep & KEY_LEFT)
        {
            int len = KbRowLen(app.kbRow);
            app.kbCol = (app.kbCol + len - 1) % len;
        }
        if (rep & KEY_RIGHT)
        {
            int len = KbRowLen(app.kbRow);
            app.kbCol = (app.kbCol + 1) % len;
        }
        if (rep & (KEY_UP | KEY_DOWN))
        {
            int oldLen = KbRowLen(app.kbRow);
            app.kbRow = (rep & KEY_DOWN) ? ((app.kbRow + 1) % 5) : ((app.kbRow + 4) % 5);
            int newLen = KbRowLen(app.kbRow);
            if (oldLen > 1 && newLen > 1)
                app.kbCol = (app.kbCol * (newLen - 1) + (oldLen - 1) / 2) / (oldLen - 1);
            else
                app.kbCol = 0;
        }
        if (down & KEY_A)
        {
            ActivateKeyboardKey(app, app.kbRow, app.kbCol);
            return;
        }

        if (!tapped) return;

        if (Rect{190, 0, 66, 24}.Contains(tx, ty))
        {
            app.mode = ScreenMode::WifiScan;
            return;
        }
        if (ty >= 53 && ty < 77 && tx >= 3)
        {
            int col = (tx - 3) / 25;
            if (col >= 0 && col < 10 && ((tx - 3) % 25) < 23)
            {
                app.kbRow = 0; app.kbCol = col;
                ActivateKeyboardKey(app, 0, col);
            }
            return;
        }
        if (ty >= 80 && ty < 104 && tx >= 3)
        {
            int col = (tx - 3) / 25;
            if (col >= 0 && col < 10 && ((tx - 3) % 25) < 23)
            {
                app.kbRow = 1; app.kbCol = col;
                ActivateKeyboardKey(app, 1, col);
            }
            return;
        }
        if (ty >= 107 && ty < 131 && tx >= 15)
        {
            int col = (tx - 15) / 25;
            if (col >= 0 && col < 9 && ((tx - 15) % 25) < 23)
            {
                app.kbRow = 2; app.kbCol = col;
                ActivateKeyboardKey(app, 2, col);
            }
            return;
        }
        if (ty >= 134 && ty < 158)
        {
            if (Rect{3, 134, 36, 24}.Contains(tx, ty))   { app.kbRow = 3; app.kbCol = 0; ActivateKeyboardKey(app, 3, 0); return; }
            if (Rect{212, 134, 41, 24}.Contains(tx, ty)) { app.kbRow = 3; app.kbCol = 8; ActivateKeyboardKey(app, 3, 8); return; }
            if (tx >= 42 && tx < 210)
            {
                int col = (tx - 42) / 24;
                if (col >= 0 && col < 7 && ((tx - 42) % 24) < 22)
                {
                    app.kbRow = 3; app.kbCol = 1 + col;
                    ActivateKeyboardKey(app, 3, 1 + col);
                }
                return;
            }
        }
        if (ty >= 162 && ty < 186)
        {
            if (Rect{4, 162, 42, 24}.Contains(tx, ty))   { app.kbRow = 4; app.kbCol = 0; ActivateKeyboardKey(app, 4, 0); return; }
            if (Rect{50, 162, 96, 24}.Contains(tx, ty))  { app.kbRow = 4; app.kbCol = 1; ActivateKeyboardKey(app, 4, 1); return; }
            if (Rect{150, 162, 42, 24}.Contains(tx, ty)) { app.kbRow = 4; app.kbCol = 2; ActivateKeyboardKey(app, 4, 2); return; }
            if (Rect{196, 162, 56, 24}.Contains(tx, ty)) { app.kbRow = 4; app.kbCol = 3; ActivateKeyboardKey(app, 4, 3); return; }
        }
    }

    void SelectScannedAp(AppState& app)
    {
        if (app.scannedAps.empty() || app.apSel >= static_cast<int>(app.scannedAps.size())) return;
        const auto& ap = app.scannedAps[app.apSel];
        if (!ap.compatible)
        {
            ShowToast(app, "Network security unsupported", ActiveTheme(app).rose);
            return;
        }

        app.targetAp = ap;
        if (ap.security == 0)
        {
            app.passInput.clear();
            SubmitWifiPassword(app);
            return;
        }

        std::string savedSsid, savedPass;
        if (SdStorage::ReadOptionalWifiConfig(savedSsid, savedPass) && savedSsid == ap.ssid)
            app.passInput = savedPass;
        else
            app.passInput.clear();

        app.kbPage = 0;
        app.kbRow = 1;
        app.kbCol = 0;
        app.mode = ScreenMode::WifiPassword;
    }

    void ActivateHubTile(AppState& app, int idx, Canvas& topC, Canvas& botC)
    {
        if (idx < static_cast<int>(app.pkgs.size()))
            RunInstallPackage(app, idx, topC, botC);
        else if (idx == 4)
            OpenCoversScreen(app, topC, botC);
        else if (idx == 5)
            OpenWifiDropScreen(app);
    }

    void HandleInput(AppState& app, uint32_t down, uint32_t rep, bool tapped, int tx, int ty,
                     Canvas& topC, Canvas& botC)
    {
        if (app.mode == ScreenMode::WifiPassword)
        {
            HandleKeyboardInput(app, down, rep, tapped, tx, ty);
            return;
        }

        if (app.mode == ScreenMode::WifiScan)
        {
            if ((down & KEY_B) || (tapped && Rect{190, 0, 66, 24}.Contains(tx, ty)))
            {
                app.mode = ScreenMode::Hub;
                if (!app.wifi.IsConnected()) app.wifi.StartConnect();
                return;
            }
            if ((down & KEY_Y) || (tapped && Rect{132, 163, 116, 23}.Contains(tx, ty)))
            {
                app.wifi.StartApScan();
                app.scannedAps.clear();
                app.apSel = 0;
                app.apScroll = 0;
                return;
            }

            int n = static_cast<int>(app.scannedAps.size());
            if (n > 0)
            {
                if (rep & KEY_DOWN) app.apSel = (app.apSel + 1) % n;
                if (rep & KEY_UP)   app.apSel = (app.apSel - 1 + n) % n;
                if (app.apSel < app.apScroll) app.apScroll = app.apSel;
                if (app.apSel >= app.apScroll + 4) app.apScroll = app.apSel - 3;

                if (tapped && ty >= 30 && ty < 158)
                {
                    int row = (ty - 30) / 32;
                    int idx = app.apScroll + row;
                    if (row >= 0 && row < 4 && idx < n)
                    {
                        if (idx == app.apSel) SelectScannedAp(app);
                        else app.apSel = idx;
                    }
                }
                if ((down & KEY_A) || (tapped && Rect{8, 163, 116, 23}.Contains(tx, ty)))
                {
                    SelectScannedAp(app);
                }
            }
            return;
        }

        if (down & KEY_START)
        {
            app.menuOpen = !app.menuOpen;
            app.menuSel = 0;
            return;
        }

        if (app.menuOpen)
        {
            if (rep & KEY_DOWN) app.menuSel = (app.menuSel + 1) % 5;
            if (rep & KEY_UP)   app.menuSel = (app.menuSel + 4) % 5;
            if (down & KEY_B) { app.menuOpen = false; return; }
            if (down & KEY_A) { ActivateMenuRow(app, app.menuSel, topC, botC); return; }
            if (tapped)
            {
                if (!Rect{18, 14, 220, 164}.Contains(tx, ty)) { app.menuOpen = false; return; }
                if (ty < 36 && tx > 170) { app.menuOpen = false; return; }
                for (int i = 0; i < 5; ++i)
                {
                    if (Rect{28, 41 + i * 26, 200, 22}.Contains(tx, ty))
                    {
                        app.menuSel = i;
                        ActivateMenuRow(app, i, topC, botC);
                        return;
                    }
                }
            }
            return;
        }

        if (down & KEY_SELECT)
        {
            app.darkTheme = !app.darkTheme;
            ShowToast(app, app.darkTheme ? "Theme: DS Dark" : "Theme: DS Light", ActiveTheme(app).text);
            return;
        }

        if (!app.fatOk) return;

        if (app.mode == ScreenMode::Hub)
        {
            // Top bar touch: Wi-Fi Setup pill (left) + Menu (right)
            if (tapped && ty < 25)
            {
                if (Rect{6, 2, 186, 21}.Contains(tx, ty))  { OpenWifiScanner(app, ScreenMode::Hub); return; }
                if (Rect{196, 2, 56, 21}.Contains(tx, ty)) { app.menuOpen = true; app.menuSel = 0; return; }
            }

            // Instant hardware shortcuts from Hub!
            if (down & KEY_R) { OpenWifiDropScreen(app); return; }
            if (down & KEY_L) { OpenCoversScreen(app, topC, botC); return; }
            if (down & KEY_X) { OpenWifiScanner(app, ScreenMode::Hub); return; }

            // 3x2 grid navigation (0..5)
            if (rep & KEY_RIGHT) app.gridSel = (app.gridSel + 1) % 6;
            if (rep & KEY_LEFT)  app.gridSel = (app.gridSel + 5) % 6;
            if (rep & KEY_DOWN)  app.gridSel = (app.gridSel + 3) % 6;
            if (rep & KEY_UP)    app.gridSel = (app.gridSel + 3) % 6;

            if (tapped)
            {
                if (tx >= 11 && ty >= 32 && ty < 156)
                {
                    int col = (tx - 11) / 80;
                    int row = (ty - 32) / 64;
                    int lx = (tx - 11) % 80;
                    int ly = (ty - 32) % 64;
                    if (col >= 0 && col < 3 && row >= 0 && row < 2 && lx < 74 && ly < 58)
                    {
                        int idx = row * 3 + col;
                        if (idx == app.gridSel)
                            ActivateHubTile(app, idx, topC, botC);
                        else
                            app.gridSel = idx;
                        return;
                    }
                }
                else if (Rect{8, 162, 116, 24}.Contains(tx, ty))
                {
                    ActivateHubTile(app, app.gridSel, topC, botC);
                    return;
                }
                else if (Rect{132, 162, 116, 24}.Contains(tx, ty))
                {
                    RunUpdateAll(app, topC, botC);
                    return;
                }
            }

            if (down & KEY_A) ActivateHubTile(app, app.gridSel, topC, botC);
            if (down & KEY_Y) RunUpdateAll(app, topC, botC);
        }
        else if (app.mode == ScreenMode::Covers)
        {
            if ((down & KEY_B) || (tapped && Rect{190, 0, 66, 24}.Contains(tx, ty)))
            {
                app.mode = ScreenMode::Hub;
                return;
            }
            if (tapped)
            {
                if (Rect{18, 34, 220, 32}.Contains(tx, ty))  { RunDownloadCovers(app, false, topC, botC); return; }
                if (Rect{18, 72, 220, 26}.Contains(tx, ty))  { RunDownloadCovers(app, true, topC, botC); return; }
                if (Rect{18, 104, 220, 24}.Contains(tx, ty))
                {
                    RunScanCoversAsync(app, true, topC, botC);
                    if (app.coversScanned) ShowToast(app, "Rescanned " + app.coverSum.folder, ActiveTheme(app).text);
                    return;
                }
            }
            if (down & KEY_A) RunDownloadCovers(app, false, topC, botC);
            if (down & KEY_Y) RunDownloadCovers(app, true, topC, botC);
            if (down & KEY_X)
            {
                RunScanCoversAsync(app, true, topC, botC);
                if (app.coversScanned) ShowToast(app, "Rescanned " + app.coverSum.folder, ActiveTheme(app).text);
            }
        }
        else if (app.mode == ScreenMode::SdExplorer)
        {
            int n = static_cast<int>(app.expEntries.size());
            auto performDelete = [&]() {
                if (app.expSel < 0 || app.expSel >= n) return;
                std::string rel = ExplorerEntryRelPath(app, app.expSel);
                std::string name = app.expEntries[app.expSel].name;
                app.expConfirmOpen = false;
                app.expConfirmSel = 0;
                if (SdStorage::IsProtectedPath(rel))
                {
                    ShowToast(app, "Protected system path!", ActiveTheme(app).gold);
                    return;
                }
                if (SdStorage::RemoveRecursive(SdStorage::ResolvePath(rel), 0))
                {
                    SdStorage::SyncPackagesWithDisk(app.pkgs);
                    app.coversScanned = false;
                    int prevSel = app.expSel;
                    LoadExplorerDir(app, app.expDir);
                    if (!app.expEntries.empty())
                    {
                        app.expSel = std::min(prevSel, static_cast<int>(app.expEntries.size()) - 1);
                        if (app.expSel >= 5) app.expScroll = app.expSel - 4;
                    }
                    ShowToast(app, "Deleted " + name, ActiveTheme(app).emerald);
                }
                else
                {
                    ShowToast(app, "Delete failed: " + name, ActiveTheme(app).rose);
                }
            };

            if (app.expConfirmOpen)
            {
                if (down & KEY_B) { app.expConfirmOpen = false; app.expConfirmSel = 0; return; }
                if (down & (KEY_LEFT | KEY_RIGHT)) app.expConfirmSel = 1 - app.expConfirmSel;
                if (tapped)
                {
                    if (Rect{26, 116, 94, 24}.Contains(tx, ty)) { app.expConfirmOpen = false; app.expConfirmSel = 0; return; }
                    if (Rect{136, 116, 94, 24}.Contains(tx, ty)) { performDelete(); return; }
                    if (!Rect{16, 40, 224, 112}.Contains(tx, ty)) { app.expConfirmOpen = false; app.expConfirmSel = 0; return; }
                }
                if (down & KEY_A)
                {
                    if (app.expConfirmSel == 1) performDelete();
                    else { app.expConfirmOpen = false; app.expConfirmSel = 0; }
                }
                return;
            }

            if ((down & KEY_B) || (tapped && Rect{190, 0, 66, 24}.Contains(tx, ty)))
            {
                ExplorerGoUpOrHub(app);
                return;
            }
            if ((down & KEY_Y) || (tapped && Rect{88, 162, 80, 24}.Contains(tx, ty)))
            {
                ExplorerQuickJump(app);
                return;
            }

            if (n > 0)
            {
                if (rep & KEY_DOWN) app.expSel = (app.expSel + 1) % n;
                if (rep & KEY_UP)   app.expSel = (app.expSel - 1 + n) % n;
                if (rep & KEY_R)    app.expSel = std::min(n - 1, app.expSel + 5);
                if (rep & KEY_L)    app.expSel = std::max(0, app.expSel - 5);
                if (app.expSel < app.expScroll) app.expScroll = app.expSel;
                if (app.expSel >= app.expScroll + 5) app.expScroll = app.expSel - 4;

                auto tryOpen = [&]() {
                    const auto& e = app.expEntries[app.expSel];
                    if (e.isDir) LoadExplorerDir(app, ExplorerEntryRelPath(app, app.expSel));
                    else ExplorerGoUpOrHub(app);
                };

                auto tryAskDelete = [&]() {
                    std::string rel = ExplorerEntryRelPath(app, app.expSel);
                    if (SdStorage::IsProtectedPath(rel))
                    {
                        ShowToast(app, "Protected system path!", ActiveTheme(app).gold);
                        return;
                    }
                    app.expConfirmOpen = true;
                    app.expConfirmSel = 0; // Always default to Cancel!
                };

                if (tapped)
                {
                    if (ty >= 29 && ty < 159 && tx >= 8 && tx < 244)
                    {
                        int row = (ty - 29) / 26;
                        int idx = app.expScroll + row;
                        if (row >= 0 && row < 5 && idx < n)
                        {
                            if (idx == app.expSel && app.expEntries[idx].isDir)
                                LoadExplorerDir(app, ExplorerEntryRelPath(app, idx));
                            else
                                app.expSel = idx;
                        }
                        return;
                    }
                    if (Rect{8, 162, 74, 24}.Contains(tx, ty))   { tryOpen(); return; }
                    if (Rect{174, 162, 74, 24}.Contains(tx, ty)) { tryAskDelete(); return; }
                }
                if (down & KEY_A) tryOpen();
                if (down & KEY_X) tryAskDelete();
            }
            else if ((down & KEY_A) || (tapped && Rect{8, 162, 74, 24}.Contains(tx, ty)))
            {
                ExplorerGoUpOrHub(app);
            }
        }
        else // ScreenMode::WifiDrop
        {
            if ((down & KEY_B) || (tapped && Rect{190, 0, 66, 24}.Contains(tx, ty)))
            {
                StopDropServer(app);
                app.mode = ScreenMode::Hub;
                return;
            }
            if (tapped && Rect{24, 36, 208, 32}.Contains(tx, ty))
            {
                ToggleDropServer(app);
                return;
            }
            if (down & KEY_A) ToggleDropServer(app);
            if (down & KEY_X) OpenWifiScanner(app, ScreenMode::WifiDrop);
        }
    }
}

int main(int argc, char** argv)
{
    videoSetMode(MODE_5_2D);
    videoSetModeSub(MODE_5_2D);
    vramSetBankA(VRAM_A_MAIN_BG);
    vramSetBankC(VRAM_C_SUB_BG);
    lcdMainOnBottom();

    gBotBgId = bgInit(2, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    gTopBgId = bgInitSub(2, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    keysSetRepeat(22, 6);

    Canvas topCanvas(gTopBackBuf);
    Canvas botCanvas(gBotBackBuf);

    AppState& app = gApp;
    app.pkgs = DefaultPackages();

    // Instant splash before SD mount
    topCanvas.Clear(kDarkTheme.bg);
    botCanvas.Clear(kDarkTheme.bg);
    topCanvas.BlitSprite16(120, 74, SpriteId::Cloud, kDarkTheme);
    topCanvas.DrawTextCentered(128, 98, "DS Y Updater", kDarkTheme.text, 1);
    topCanvas.DrawTextCentered(128, 112, "Loading tools & Wi-Fi...", kDarkTheme.textMuted, 1);
    FlushScreens();

    app.fatOk = fatInitDefault();
    if (app.fatOk)
    {
        SdStorage::InitDrivePrefix();
        app.darkTheme = SdStorage::LoadDarkThemeFromPicoConfig();
        SdStorage::SyncPackagesWithDisk(app.pkgs);
    }

    // NOTE: curl_global_init() is called lazily AFTER Wi-Fi / lwIP is connected!
    app.wifi.StartConnect();

    // First-time smart Wi-Fi flow: if no saved /_pico/wifi.txt and no console WFC slots,
    // immediately open the 2.4GHz Wi-Fi Scanner so the user connects on step 1!
    if (app.wifi.GetState() == WifiState::Failed)
    {
        OpenWifiScanner(app, ScreenMode::Hub);
    }

    while (app.running)
    {
        ++app.cursorBlink;
        app.wifi.Update();

        // Periodically refresh scanned Wi-Fi list while on WifiScan screen
        if (app.mode == ScreenMode::WifiScan)
        {
            if (++app.scanRefreshTick >= 30)
            {
                app.scanRefreshTick = 0;
                app.scannedAps = app.wifi.GetScannedAps();
                if (app.apSel >= static_cast<int>(app.scannedAps.size()))
                    app.apSel = std::max(0, static_cast<int>(app.scannedAps.size()) - 1);
            }
        }

        // Auto-fetch updates.json once right after Wi-Fi connects (when on Hub)
        if (app.mode == ScreenMode::Hub && app.wifi.IsConnected() && app.fatOk && !app.autoChecked)
        {
            app.autoChecked = true;
            RunCheckUpdates(app, topCanvas, botCanvas, true);
        }

        // Auto-start Wi-Fi Drop server as soon as Wi-Fi connects if user is waiting on WifiDrop screen
        if (app.mode == ScreenMode::WifiDrop && app.wifi.IsConnected() && app.fatOk &&
            !app.server.IsRunning() && !app.dropUserStopped)
        {
            StartDropServer(app, true);
        }

        // Non-blocking poll for mDNS (http://dsy.local) and Browser Wi-Fi Drop when active
        if (app.mode == ScreenMode::WifiDrop && app.server.IsRunning() && app.wifi.IsConnected())
        {
            app.mdns.Poll();
            app.server.Poll([&](const DropTransferState& st) {
                app.dropProg = st;
                DrawTopScreen(topCanvas, app);
                DrawBottomScreen(botCanvas, app);
                FlushScreens();
                scanKeys();
                return (keysDown() & KEY_B) == 0;
            });
        }

        scanKeys();
        uint32_t down = keysDown();
        uint32_t rep = keysDownRepeat();
        touchPosition tp{};
        bool tapped = (down & KEY_TOUCH) != 0;
        if (tapped) touchRead(&tp);

        HandleInput(app, down, rep, tapped, tp.px, tp.py, topCanvas, botCanvas);

        if (app.toastTimer > 0) --app.toastTimer;

        DrawTopScreen(topCanvas, app);
        DrawBottomScreen(botCanvas, app);
        FlushScreens();
    }

    // Visual feedback while ARM7 completes clean Wi-Fi hardware teardown
    const auto& t = ActiveTheme(app);
    topCanvas.Clear(t.bg);
    botCanvas.Clear(t.bg);
    topCanvas.DrawTextCentered(128, 92, "Closing Wi-Fi & returning...", t.textMuted, 1);
    FlushScreens();

    StopDropServer(app);
    OtaUpdater::GlobalCleanup();
    app.wifi.Shutdown();
    return 0;
}
