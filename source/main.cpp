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
    // Dedicated 64 KB EWRAM stack for libcurl + mbedTLS (prevents 15 KB DTCM stack overflow!)
    alignas(8) uint8_t gOtaWorkerStack[64 * 1024];
    int gTopBgId = 0;
    int gBotBgId = 0;

    enum class Tab : uint8_t
    {
        Updates = 0,
        Covers,
        WifiDrop
    };

    enum class ScreenMode : uint8_t
    {
        Main = 0,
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

        ScreenMode mode = ScreenMode::Main;
        Tab tab = Tab::Updates;
        std::vector<UpdatePackage> pkgs;
        int gridSel = 0; // 0..4 = packages, 5 = Wi-Fi Setup tile

        WifiManager wifi;
        HttpFileServer server;
        MdnsResponder mdns;
        QrCodeV2 dropQr;
        std::string dropQrUrl;

        // Wi-Fi Scanner & Touch Keyboard state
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

        // Live transfer overlays
        bool otaBusy = false;
        bool coverBusy = false;
        int otaAnimTick = 0;
        TransferProgress otaProg;
        DropTransferState dropProg;

        // Built-in DS Box Art Cover Downloader state
        bool coversScanned = false;
        CoverScanSummary coverSum;
        std::vector<RomCoverItem> coverItems;
        CoverProgress coverProg;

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
        else if (app.wifi.GetState() == WifiState::Connecting ||
                 app.wifi.GetState() == WifiState::ScanningCustom ||
                 app.wifi.GetState() == WifiState::ScanningList)
            wifiDot = t.gold;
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
            // Smooth animated bouncing bar so user always sees the app is alive during DNS/TLS!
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

        // Active cover batch download progress card (with LIVE 53x48 RGB555 cover preview!)
        if (app.coverBusy)
        {
            c.DrawRoundedRect(10, 26, 236, 134, 10, t.card, t.sky);
            c.DrawText(20, 35, "Downloading DS Box Art", t.text, 1);

            // Live 53x48 cover thumbnail on the left
            c.DrawRoundedRect(18, 52, 57, 52, 5, t.statusBar, app.coverProg.hasPreview ? t.emerald : t.cardBorder);
            if (app.coverProg.hasPreview)
            {
                for (int ty = 0; ty < kCoverThumbH; ++ty)
                {
                    for (int tx = 0; tx < kCoverThumbW; ++tx)
                    {
                        c.PutPixel(20 + tx, 54 + ty, app.coverProg.preview53x48[ty * kCoverThumbW + tx]);
                    }
                }
            }
            else
            {
                c.BlitSprite16(38, 70, SpriteId::Download, t);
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
                std::string secLine = std::string("Security: ") + SecurityLabel(app.targetAp.security) + "  |  Tap OK to connect";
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

        // Compact Wi-Fi status strip
        uint16_t wfBorder = app.wifi.IsConnected() ? t.emerald
                          : (app.wifi.GetState() == WifiState::Failed ? t.rose : t.gold);
        c.DrawRoundedRect(10, 24, 236, 24, 6, t.card, wfBorder);
        c.BlitSprite16(16, 28, app.wifi.GetState() == WifiState::Failed ? SpriteId::Warn : SpriteId::Wifi, t);
        c.DrawTextClipped(36, 32, 166, app.wifi.GetStatusText().c_str(), t.text, 1);
        c.DrawTextRight(240, 32, app.wifi.IsDsiWifi() ? "DSi" : "DS", t.textSubtle, 1);

        if (app.tab == Tab::Updates)
        {
            if (app.gridSel == 5)
            {
                // Wi-Fi Setup tile details
                c.DrawRoundedRect(10, 54, 236, 114, 8, t.card, wfBorder);
                c.DrawRoundedRect(18, 62, 40, 40, 7, t.statusBar, t.cardBorder);
                c.BlitSprite16(30, 74, SpriteId::Wifi, t);

                c.DrawText(66, 65, "Wi-Fi Setup & Scanner", t.text, 1);
                c.DrawTextClipped(66, 79, 172, "Scan 2.4GHz networks & save password", t.textMuted, 1);
                c.DrawHLine(18, 108, 220, t.cardBorder);

                char diag[64];
                std::snprintf(diag, sizeof(diag), "Mode: %s   Console WFC Slots: %d",
                              app.wifi.IsDsiWifi() ? "DSi (WPA2)" : "DS (Open/WEP)",
                              app.wifi.GetWfcSlotCount());
                c.DrawTextClipped(20, 116, 218, diag, t.textMuted, 1);

                std::string ipLine = app.wifi.IsConnected()
                                         ? ("IP: " + app.wifi.GetIpString() + "  (Connected)")
                                         : "Not connected — Press A to scan Wi-Fi";
                c.DrawTextClipped(20, 132, 218, ipLine.c_str(), app.wifi.IsConnected() ? t.emerald : t.sky, 1);
                c.DrawTextClipped(20, 148, 218, "Saved config: /_pico/wifi.txt", t.textSubtle, 1);

                c.DrawTextCentered(128, 179, "A: Open Wi-Fi Scanner   START: Menu", t.textSubtle, 1);
            }
            else if (app.gridSel < static_cast<int>(app.pkgs.size()))
            {
                const auto& p = app.pkgs[app.gridSel];
                c.DrawRoundedRect(10, 54, 236, 114, 8, t.card, p.hasUpdate ? t.sky : t.cardBorder);

                // Real 32x32 NDS icon inside crisp 40x40 frame!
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

                c.DrawTextCentered(128, 179, "A: Install/Update   Y: Update All   START: Menu", t.textSubtle, 1);
            }
        }
        else if (app.tab == Tab::Covers)
        {
            // Built-in DS Box Art Cover Downloader top card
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
                c.BlitSprite16(38, 80, SpriteId::Folder, t);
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

            c.DrawTextCentered(128, 179, "A: Download Missing   Y: All   X: Rescan", t.textSubtle, 1);
        }
        else
        {
            // Wi-Fi Drop Top Hero (http://dsy.local + IP + crisp scannable QR Code!)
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
                c.DrawText(42, 77, "Server stopped", t.textMuted, 1);

                c.DrawRoundedRect(20, 96, 216, 24, 6, t.statusBar, t.cardBorder);
                c.DrawTextCentered(128, 104,
                                   app.wifi.IsConnected() ? "Press A for http://dsy.local + QR" : "Open Wi-Fi Setup to connect first",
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

            c.DrawTextCentered(128, 179, "A: Start/Stop   L/R: Switch Tab   START: Menu", t.textSubtle, 1);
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
    // Touch Keyboard Definitions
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
        // Header
        c.FillRect(0, 0, kScreenW, 24, t.statusBar);
        c.DrawHLine(0, 24, kScreenW, t.cardBorder);
        char title[36];
        std::snprintf(title, sizeof(title), "Password (%d)", static_cast<int>(app.passInput.size()));
        c.DrawText(10, 8, title, t.text, 1);
        c.DrawRoundedRect(194, 4, 54, 16, 4, t.pill, t.cardBorder);
        c.DrawTextCentered(221, 8, "Cancel", t.text, 1);

        // Preview field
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
            // Keep emerald OK highlighted cleanly even when selected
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

        // Row 0: 10 keys
        for (int i = 0; i < 10; ++i)
        {
            char s[2] = { kKbRow0[pg][i], '\0' };
            drawKey(0, i, 3 + i * 25, 53, 23, 24, s, t.card, t.cardBorder, t.text);
        }
        // Row 1: 10 keys
        for (int i = 0; i < 10; ++i)
        {
            char s[2] = { kKbRow1[pg][i], '\0' };
            drawKey(1, i, 3 + i * 25, 80, 23, 24, s, t.card, t.cardBorder, t.text);
        }
        // Row 2: 9 keys
        for (int i = 0; i < 9; ++i)
        {
            char s[2] = { kKbRow2[pg][i], '\0' };
            drawKey(2, i, 15 + i * 25, 107, 23, 24, s, t.card, t.cardBorder, t.text);
        }
        // Row 3: Shift + 7 keys + Del
        bool shiftOn = (pg == 1);
        drawKey(3, 0, 3, 134, 36, 24, shiftOn ? "ABC" : "abc", shiftOn ? t.sky : t.pill, shiftOn ? t.sky : t.cardBorder,
                shiftOn ? t.accentText : t.text);
        for (int i = 0; i < 7; ++i)
        {
            char s[2] = { kKbRow3[pg][i], '\0' };
            drawKey(3, 1 + i, 42 + i * 24, 134, 22, 24, s, t.card, t.cardBorder, t.text);
        }
        drawKey(3, 8, 212, 134, 41, 24, "Del", t.pill, t.cardBorder, t.rose);

        // Row 4: Sym, Space, Clear, Connect/OK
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
        c.DrawRoundedRect(18, 26, 220, 142, 10, t.statusBar, t.cardBorderSelected);
        c.DrawText(30, 36, "Menu", t.text, 1);
        c.DrawTextRight(226, 36, "B: Close", t.textSubtle, 1);
        c.DrawHLine(28, 49, 200, t.cardBorder);

        const char* labels[4] = {
            "Appearance",
            "Wi-Fi Setup",
            "Check Updates",
            "Exit to Launcher"
        };
        const char* values[4] = {
            app.darkTheme ? "DS Dark" : "DS Light",
            "Scan AP",
            "Refresh",
            "Quit"
        };

        for (int i = 0; i < 4; ++i)
        {
            int y = 56 + i * 26;
            bool sel = (i == app.menuSel);
            c.DrawRoundedRect(28, y, 200, 22, 5, sel ? t.cardSelected : t.card,
                              sel ? t.cardBorderSelected : t.cardBorder);
            uint16_t lcol = (i == 3) ? t.rose : t.text;
            c.DrawText(36, y + 7, labels[i], lcol, 1);
            c.DrawTextRight(220, y + 7, values[i], i == 3 ? t.rose : t.textMuted, 1);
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

        // Top 3-tab bar + Menu button
        c.FillRect(0, 0, kScreenW, 25, t.statusBar);
        c.DrawHLine(0, 25, kScreenW, t.cardBorder);

        bool updTab = (app.tab == Tab::Updates);
        bool covTab = (app.tab == Tab::Covers);
        bool drpTab = (app.tab == Tab::WifiDrop);

        c.DrawRoundedRect(6, 4, 62, 17, 5, updTab ? t.cardSelected : t.statusBar,
                          updTab ? t.sky : t.cardBorder);
        c.DrawTextCentered(37, 9, "Updates", updTab ? t.text : t.textMuted, 1);

        c.DrawRoundedRect(72, 4, 58, 17, 5, covTab ? t.cardSelected : t.statusBar,
                          covTab ? t.sky : t.cardBorder);
        c.DrawTextCentered(101, 9, "Covers", covTab ? t.text : t.textMuted, 1);

        c.DrawRoundedRect(134, 4, 58, 17, 5, drpTab ? t.cardSelected : t.statusBar,
                          drpTab ? t.emerald : t.cardBorder);
        c.DrawTextCentered(163, 9, "Wi-Fi", drpTab ? t.text : t.textMuted, 1);

        c.DrawRoundedRect(198, 4, 52, 17, 5, t.pill, t.cardBorder);
        c.DrawTextCentered(224, 9, "Menu", t.text, 1);

        if (app.otaBusy || app.coverBusy)
        {
            c.DrawRoundedRect(24, 62, 208, 66, 8, t.card, t.cardBorder);
            c.DrawTextCentered(128, 76, app.coverBusy ? "Downloading covers..." : "Transfer in progress...", t.text, 1);
            c.DrawTextCentered(128, 92, "Do not power off your console.", t.textMuted, 1);

            c.DrawRoundedRect(76, 108, 104, 16, 4, t.statusBar, t.rose);
            c.DrawTextCentered(128, 112, "B: Cancel", t.rose, 1);
            return;
        }

        if (app.tab == Tab::Updates)
        {
            // Minimalist 3x2 Icon Grid (5 real 32x32 NDS tool icons + 6th Wi-Fi Setup tile!)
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

                if (i < 5 && i < static_cast<int>(app.pkgs.size()))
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

                    // Status indicator pip in top-right corner
                    uint16_t pipCol = !p.installed ? t.gold : (p.hasUpdate ? t.sky : t.emerald);
                    c.FillRect(x + tileW - 9, y + 5, 5, 5, pipCol);
                }
                else
                {
                    // Tile 5: Wi-Fi Setup shortcut!
                    uint16_t wfCol = app.wifi.IsConnected() ? t.emerald
                                   : (app.wifi.GetState() == WifiState::Failed ? t.rose : t.gold);
                    uint16_t border = sel ? t.cardBorderSelected : wfCol;
                    c.DrawRoundedRect(x, y, tileW, tileH, 8, sel ? t.cardSelected : t.card, border);
                    if (sel)
                        c.DrawRoundedRect(x + 1, y + 1, tileW - 2, tileH - 2, 7, t.cardSelected, t.cardBorderSelected);

                    c.BlitSprite16(x + (tileW - 16) / 2, y + 14, SpriteId::Wifi, t);
                    c.DrawTextCentered(x + tileW / 2, y + 43, "Wi-Fi", sel ? t.text : wfCol, 1);
                    c.FillRect(x + tileW - 9, y + 5, 5, 5, wfCol);
                }
            }

            // Bottom Action Bar
            int updCount = CountAvailableUpdates(app);
            bool canNet = app.wifi.IsConnected() && app.fatOk;

            if (app.gridSel == 5)
            {
                c.DrawRoundedRect(8, 162, 116, 24, 6, t.sky, t.sky);
                c.DrawTextCentered(66, 170, "A: Wi-Fi Setup", t.accentText, 1);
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
        else if (app.tab == Tab::Covers)
        {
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
            c.DrawRoundedRect(18, 36, 220, 32, 8, pFill, pFill);
            c.DrawTextCentered(128, 48, missBtn, t.accentText, 1);

            c.DrawRoundedRect(18, 76, 220, 26, 7, t.card, canNet ? t.cardBorderSelected : t.cardBorder);
            c.DrawTextCentered(128, 85, "Y: Redownload All Covers", canNet ? t.text : t.textSubtle, 1);

            c.DrawRoundedRect(18, 110, 220, 50, 8, t.card, t.cardBorder);
            c.DrawText(28, 119, "Instant DS Y Launcher Covers:", t.text, 1);
            c.DrawText(28, 132, "- Matches GameID (works if renamed!)", t.textMuted, 1);
            c.DrawText(28, 145, "- 256-color Median-Cut BMP (106x96)", t.textMuted, 1);

            c.DrawTextCentered(128, 170, "X: Rescan /roms   |   L/R: Switch Tab", t.textSubtle, 1);
        }
        else
        {
            // Wi-Fi Drop Bottom Screen
            bool running = app.server.IsRunning();
            bool canStart = app.wifi.IsConnected() && app.fatOk;

            uint16_t btnFill = running ? t.rose : (canStart ? t.emerald : t.gold);
            uint16_t btnBorder = btnFill;
            const char* btnLabel = running ? "Stop Wi-Fi Drop Server"
                                 : (canStart ? "Start Wi-Fi Drop Server" : "Open Wi-Fi Setup First");

            c.DrawRoundedRect(28, 38, 200, 32, 8, btnFill, btnBorder);
            c.DrawTextCentered(128, 50, btnLabel, t.accentText, 1);

            c.DrawRoundedRect(14, 80, 228, 76, 8, t.card, t.cardBorder);
            c.DrawText(24, 90,  "How to transfer files:", t.text, 1);
            c.DrawText(24, 105, "1. Join same Wi-Fi on Phone or PC", t.textMuted, 1);
            c.DrawText(24, 118, "2. Scan QR or open http://dsy.local", t.sky, 1);
            c.DrawText(24, 131, "3. Upload/Download ROMs & saves!", t.textMuted, 1);
            c.DrawText(24, 144, "No FTP app required.", t.emerald, 1);

            c.DrawTextCentered(128, 169, "Wi-Fi credentials saved in /_pico/wifi.txt", t.textSubtle, 1);
        }

        if (app.menuOpen)
        {
            DrawMenuOverlay(c, app, t);
        }
    }

    // -------------------------------------------------------------------------
    // Actions
    // -------------------------------------------------------------------------
    void OpenWifiScanner(AppState& app)
    {
        if (app.server.IsRunning()) { app.server.Stop(); app.mdns.Stop(); }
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
        if (app.server.IsRunning()) { app.server.Stop(); app.mdns.Stop(); }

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
            OpenWifiScanner(app);
            return;
        }
        if (app.server.IsRunning()) { app.server.Stop(); app.mdns.Stop(); }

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
            OpenWifiScanner(app);
            return;
        }
        int totalUpd = CountAvailableUpdates(app);
        if (totalUpd == 0)
        {
            RunCheckUpdates(app, topC, botC, false);
            return;
        }

        if (app.server.IsRunning()) { app.server.Stop(); app.mdns.Stop(); }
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

    void EnsureCoversScanned(AppState& app, bool force = false)
    {
        if (!app.fatOk) return;
        if (app.coversScanned && !force) return;
        app.coverSum = CoverDownloader::ScanRoms(app.coverItems);
        app.coversScanned = true;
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
            OpenWifiScanner(app);
            return;
        }
        EnsureCoversScanned(app, false);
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

        if (app.server.IsRunning()) { app.server.Stop(); app.mdns.Stop(); }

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

        // Refresh counts immediately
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
            app.server.Stop();
            app.mdns.Stop();
            ShowToast(app, "Wi-Fi Drop stopped", t.textMuted);
        }
        else
        {
            if (!app.wifi.IsConnected())
            {
                OpenWifiScanner(app);
                return;
            }
            if (app.server.Start(80))
            {
                app.mdns.Start("dsy.local", app.wifi.GetIpNetOrder());
                std::string ipUrl = "http://" + app.wifi.GetIpString();
                if (ipUrl != app.dropQrUrl)
                {
                    app.dropQr.Encode(ipUrl.c_str());
                    app.dropQrUrl = ipUrl;
                }
                ShowToast(app, "Ready: http://dsy.local or scan QR", t.emerald, 220);
            }
            else
            {
                ShowToast(app, "Could not start server", t.rose);
            }
        }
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
            OpenWifiScanner(app);
        }
        else if (row == 2)
        {
            app.menuOpen = false;
            app.tab = Tab::Updates;
            RunCheckUpdates(app, topC, botC, false);
        }
        else if (row == 3)
        {
            app.running = false;
        }
    }

    void SubmitWifiPassword(AppState& app)
    {
        app.mode = ScreenMode::Main;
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

        // Full D-Pad cursor navigation across all 5 keyboard rows!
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
            // Map column proportionally so moving between 10-key and 4-key rows feels natural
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

        // Top-right Cancel
        if (Rect{190, 0, 66, 24}.Contains(tx, ty))
        {
            app.mode = ScreenMode::WifiScan;
            return;
        }

        // Row 0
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
        // Row 1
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
        // Row 2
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
        // Row 3
        if (ty >= 134 && ty < 158)
        {
            if (Rect{3, 134, 36, 24}.Contains(tx, ty)) { app.kbRow = 3; app.kbCol = 0; ActivateKeyboardKey(app, 3, 0); return; }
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
        // Row 4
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
        if (ap.security == 0) // OPEN network: connect immediately!
        {
            app.passInput.clear();
            SubmitWifiPassword(app);
            return;
        }

        // Pre-fill existing password if SSID matches /_pico/wifi.txt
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
            if (down & KEY_B || (tapped && Rect{190, 0, 66, 24}.Contains(tx, ty)))
            {
                app.mode = ScreenMode::Main;
                if (!app.wifi.IsConnected()) app.wifi.StartConnect();
                return;
            }
            if (down & KEY_Y || (tapped && Rect{132, 163, 116, 23}.Contains(tx, ty)))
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
                if (down & KEY_A || (tapped && Rect{8, 163, 116, 23}.Contains(tx, ty)))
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
            if (rep & KEY_DOWN) app.menuSel = (app.menuSel + 1) % 4;
            if (rep & KEY_UP)   app.menuSel = (app.menuSel + 3) % 4;
            if (down & KEY_B) { app.menuOpen = false; return; }
            if (down & KEY_A) { ActivateMenuRow(app, app.menuSel, topC, botC); return; }
            if (tapped)
            {
                if (!Rect{18, 26, 220, 142}.Contains(tx, ty)) { app.menuOpen = false; return; }
                if (ty < 50 && tx > 170) { app.menuOpen = false; return; }
                for (int i = 0; i < 4; ++i)
                {
                    if (Rect{28, 56 + i * 26, 200, 22}.Contains(tx, ty))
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

        // Top 3-tab bar touch hits
        if (tapped && ty < 25)
        {
            if (Rect{6, 4, 62, 17}.Contains(tx, ty))   { app.tab = Tab::Updates; return; }
            if (Rect{72, 4, 58, 17}.Contains(tx, ty))  { app.tab = Tab::Covers; EnsureCoversScanned(app); return; }
            if (Rect{134, 4, 58, 17}.Contains(tx, ty)) { app.tab = Tab::WifiDrop; return; }
            if (Rect{196, 2, 56, 21}.Contains(tx, ty)) { app.menuOpen = true; app.menuSel = 0; return; }
        }

        if (down & KEY_R)
        {
            app.tab = static_cast<Tab>((static_cast<int>(app.tab) + 1) % 3);
            if (app.tab == Tab::Covers) EnsureCoversScanned(app);
            return;
        }
        if (down & KEY_L)
        {
            app.tab = static_cast<Tab>((static_cast<int>(app.tab) + 2) % 3);
            if (app.tab == Tab::Covers) EnsureCoversScanned(app);
            return;
        }

        if (!app.fatOk) return;

        if (app.tab == Tab::Updates)
        {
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
                        {
                            if (idx == 5) OpenWifiScanner(app);
                            else RunInstallPackage(app, idx, topC, botC);
                        }
                        else
                        {
                            app.gridSel = idx;
                        }
                        return;
                    }
                }
                else if (Rect{8, 162, 116, 24}.Contains(tx, ty))
                {
                    if (app.gridSel == 5) OpenWifiScanner(app);
                    else RunInstallPackage(app, app.gridSel, topC, botC);
                    return;
                }
                else if (Rect{132, 162, 116, 24}.Contains(tx, ty))
                {
                    RunUpdateAll(app, topC, botC);
                    return;
                }
            }

            if (down & KEY_A)
            {
                if (app.gridSel == 5) OpenWifiScanner(app);
                else RunInstallPackage(app, app.gridSel, topC, botC);
            }
            if (down & KEY_Y) RunUpdateAll(app, topC, botC);
            if (down & KEY_X)
            {
                if (!app.wifi.IsConnected()) OpenWifiScanner(app);
                else RunCheckUpdates(app, topC, botC, false);
            }
        }
        else if (app.tab == Tab::Covers)
        {
            if (tapped)
            {
                if (Rect{18, 36, 220, 32}.Contains(tx, ty)) { RunDownloadCovers(app, false, topC, botC); return; }
                if (Rect{18, 76, 220, 26}.Contains(tx, ty)) { RunDownloadCovers(app, true, topC, botC); return; }
            }
            if (down & KEY_A) RunDownloadCovers(app, false, topC, botC);
            if (down & KEY_Y) RunDownloadCovers(app, true, topC, botC);
            if (down & KEY_X)
            {
                EnsureCoversScanned(app, true);
                ShowToast(app, "Rescanned " + app.coverSum.folder, ActiveTheme(app).text);
            }
        }
        else
        {
            if (tapped && Rect{28, 38, 200, 32}.Contains(tx, ty))
                ToggleDropServer(app);
            if (down & KEY_A) ToggleDropServer(app);
            if (down & KEY_X && !app.wifi.IsConnected()) OpenWifiScanner(app);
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

        // Auto-fetch updates.json once right after Wi-Fi connects!
        if (app.mode == ScreenMode::Main && app.wifi.IsConnected() && app.fatOk && !app.autoChecked)
        {
            app.autoChecked = true;
            RunCheckUpdates(app, topCanvas, botCanvas, true);
        }

        // Non-blocking poll for mDNS (http://dsy.local) and Browser Wi-Fi Drop when active
        if (app.mode == ScreenMode::Main && app.server.IsRunning() && app.wifi.IsConnected())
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

    app.mdns.Stop();
    app.server.Stop();
    OtaUpdater::GlobalCleanup();
    app.wifi.Shutdown();
    return 0;
}
