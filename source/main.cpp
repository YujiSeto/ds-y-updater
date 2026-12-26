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

using namespace ui;
using namespace net;

namespace
{
    alignas(4) uint16_t gTopBackBuf[kScreenW * kScreenH];
    alignas(4) uint16_t gBotBackBuf[kScreenW * kScreenH];
    int gTopBgId = 0;
    int gBotBgId = 0;

    enum class Tab : uint8_t
    {
        Updates = 0,
        WifiDrop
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

        Tab tab = Tab::Updates;
        std::vector<UpdatePackage> pkgs;
        int pkgSel = 0;

        WifiManager wifi;
        HttpFileServer server;
        MdnsResponder mdns;
        QrCodeV2 dropQr;
        std::string dropQrUrl;

        bool autoChecked = false;
        bool manifestLoaded = false;

        // Live transfer overlays
        bool otaBusy = false;
        TransferProgress otaProg;
        DropTransferState dropProg;

        // Toast banner
        std::string toastText;
        uint16_t toastColor = 0;
        int toastTimer = 0;
    };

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
        swiWaitForVBlank();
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
        else if (app.wifi.GetState() == WifiState::Connecting || app.wifi.GetState() == WifiState::ScanningCustom) wifiDot = t.gold;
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
                         uint16_t fillCol, const ThemePalette& t)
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
        else if (innerW > 28)
        {
            // Indeterminate subtle highlight
            c.DrawRoundedFill(x + 2, y + 2, innerW / 3, h - 4, 2, fillCol);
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

        // Active OTA download progress card
        if (app.otaBusy)
        {
            c.DrawRoundedRect(12, 34, 232, 124, 10, t.card, t.sky);
            c.BlitSprite16(120, 44, SpriteId::Download, t);
            c.DrawTextCentered(128, 68, app.otaProg.phase.c_str(), t.text, 1);

            DrawProgressBar(c, 26, 88, 204, 14, app.otaProg.downloaded, app.otaProg.total, t.sky, t);

            char stats[64];
            if (app.otaProg.total > 0)
            {
                int pct = static_cast<int>((std::min(app.otaProg.downloaded, app.otaProg.total) * 100ULL) / app.otaProg.total);
                std::snprintf(stats, sizeof(stats), "%d%%  (%s / %s)", pct,
                              FormatBytes(app.otaProg.downloaded).c_str(),
                              FormatBytes(app.otaProg.total).c_str());
            }
            else if (app.otaProg.downloaded > 0)
            {
                std::snprintf(stats, sizeof(stats), "Downloaded %s...",
                              FormatBytes(app.otaProg.downloaded).c_str());
            }
            else
            {
                std::snprintf(stats, sizeof(stats), "Connecting via HTTPS (TLS)...");
            }
            c.DrawTextCentered(128, 110, stats, t.textMuted, 1);

            if (app.otaProg.speedBps > 0)
            {
                std::string spd = FormatBytes(app.otaProg.speedBps) + "/s";
                c.DrawTextCentered(128, 124, spd.c_str(), t.emerald, 1);
            }
            else
            {
                c.DrawTextCentered(128, 124, "NDS CRC-16 verified before install", t.textSubtle, 1);
            }

            c.DrawTextCentered(128, 142, "Hold/Press B to Cancel safely", t.textSubtle, 1);
            return;
        }

        // Compact Wi-Fi status strip
        uint16_t wfBorder = app.wifi.IsConnected() ? t.emerald
                          : (app.wifi.GetState() == WifiState::Failed ? t.rose : t.gold);
        c.DrawRoundedRect(10, 24, 236, 24, 6, t.card, wfBorder);
        c.BlitSprite16(16, 28, app.wifi.GetState() == WifiState::Failed ? SpriteId::Warn : SpriteId::Wifi, t);
        c.DrawTextClipped(36, 32, 160, app.wifi.GetStatusText().c_str(), t.text, 1);
        c.DrawTextRight(240, 32, app.wifi.IsDsiWifi() ? "DSi" : "DS", t.textSubtle, 1);

        if (app.tab == Tab::Updates && !app.pkgs.empty())
        {
            const auto& p = app.pkgs[app.pkgSel];
            c.DrawRoundedRect(10, 54, 236, 114, 8, t.card, p.hasUpdate ? t.sky : t.cardBorder);

            // Package header + icon badge
            c.DrawRoundedRect(18, 62, 32, 32, 6, t.statusBar, t.cardBorder);
            c.BlitSprite16(26, 70, PackageSprite(p.id), t);
            c.DrawTextClipped(58, 64, 180, p.name.c_str(), t.text, 1);
            c.DrawTextClipped(58, 78, 180, p.desc.c_str(), t.textMuted, 1);

            c.DrawHLine(18, 100, 220, t.cardBorder);

            // Version + Path details
            std::string instStr = p.installed ? (p.installedVersion.empty() ? "Installed" : p.installedVersion) : "Not installed";
            std::string latStr  = p.latestVersion.empty() ? (app.manifestLoaded ? "Latest" : "...") : p.latestVersion;

            c.DrawText(20, 108, "Local:", t.textSubtle, 1);
            c.DrawText(60, 108, instStr.c_str(), p.installed ? t.text : t.textMuted, 1);

            c.DrawText(136, 108, "Latest:", t.textSubtle, 1);
            c.DrawText(182, 108, latStr.c_str(), p.hasUpdate ? t.sky : t.emerald, 1);

            c.DrawText(20, 124, "Dest:", t.textSubtle, 1);
            c.DrawTextClipped(54, 124, 182, p.destRelPath.c_str(), t.textMuted, 1);

            uint32_t dispSize = p.expectedSize > 0 ? p.expectedSize : p.installedSize;
            std::string szLine = "Size: " + (dispSize > 0 ? FormatBytes(dispSize) : std::string("Auto")) + "  |  CRC-16 Safe";
            c.DrawTextClipped(20, 140, 216, szLine.c_str(), t.textSubtle, 1);

            // Status pill bottom-right inside card
            const char* badge = p.hasUpdate ? (p.installed ? "Update Available" : "Ready to Install") : "Up to Date";
            uint16_t bCol = p.hasUpdate ? t.sky : t.emerald;
            c.DrawText(20, 154, badge, bCol, 1);

            c.DrawTextCentered(128, 179, "A: Install/Update   Y: Update All   START: Menu", t.textSubtle, 1);
        }
        else
        {
            // Wi-Fi Drop Top Hero (with http://dsy.local + IP + crisp scannable QR Code!)
            bool running = app.server.IsRunning();
            c.DrawRoundedRect(10, 54, 236, 74, 8, t.card, running ? t.emerald : t.cardBorder);

            if (running && app.wifi.IsConnected())
            {
                // Left column: Friendly mDNS address + Direct IP
                c.BlitSprite16(17, 61, SpriteId::Upload, t);
                c.DrawText(36, 65, "Wi-Fi Drop Active", t.emerald, 1);

                c.DrawRoundedRect(17, 81, 154, 17, 4, t.statusBar, t.sky);
                c.DrawTextCentered(94, 86, "http://dsy.local", t.sky, 1);

                std::string ipUrl = "http://" + app.wifi.GetIpString();
                c.DrawRoundedRect(17, 102, 154, 17, 4, t.statusBar, t.cardBorder);
                c.DrawTextCentered(94, 107, ipUrl.c_str(), t.textMuted, 1);

                // Right column: Crisp high-contrast 25x25 QR Code (2x2 px/module + 4px white quiet zone = 58x58)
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
                            {
                                c.FillRect(qrBoxX + 4 + mx * 2, qrBoxY + 4 + my * 2, 2, 2, qrBlack);
                            }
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
                                   app.wifi.IsConnected() ? "Press A for http://dsy.local + QR" : "Waiting for Wi-Fi connection...",
                                   t.textMuted, 1);
            }

            // Activity / Live transfer box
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
            "Check Updates",
            "Reconnect Wi-Fi",
            "Exit to Launcher"
        };
        const char* values[4] = {
            app.darkTheme ? "DS Dark" : "DS Light",
            "Refresh",
            "Retry",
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

        // Top tab bar + Menu button
        c.FillRect(0, 0, kScreenW, 25, t.statusBar);
        c.DrawHLine(0, 25, kScreenW, t.cardBorder);

        bool updTab = (app.tab == Tab::Updates);
        c.DrawRoundedRect(8, 4, 88, 17, 5, updTab ? t.cardSelected : t.statusBar,
                          updTab ? t.sky : t.cardBorder);
        c.DrawTextCentered(52, 9, "Updates", updTab ? t.text : t.textMuted, 1);

        c.DrawRoundedRect(100, 4, 92, 17, 5, !updTab ? t.cardSelected : t.statusBar,
                          !updTab ? t.emerald : t.cardBorder);
        c.DrawTextCentered(146, 9, "Wi-Fi Drop", !updTab ? t.text : t.textMuted, 1);

        c.DrawRoundedRect(200, 4, 48, 17, 5, t.pill, t.cardBorder);
        c.DrawTextCentered(224, 9, "Menu", t.text, 1);

        if (app.otaBusy)
        {
            c.DrawRoundedRect(24, 62, 208, 66, 8, t.card, t.cardBorder);
            c.DrawTextCentered(128, 76, "Transfer in progress...", t.text, 1);
            c.DrawTextCentered(128, 92, "Do not power off your console.", t.textMuted, 1);

            c.DrawRoundedRect(76, 108, 104, 16, 4, t.statusBar, t.rose);
            c.DrawTextCentered(128, 112, "B: Cancel", t.rose, 1);
            return;
        }

        if (app.tab == Tab::Updates)
        {
            int n = std::min(5, static_cast<int>(app.pkgs.size()));
            for (int i = 0; i < n; ++i)
            {
                const auto& p = app.pkgs[i];
                int y = 30 + i * 26;
                bool sel = (i == app.pkgSel);
                uint16_t border = sel ? t.cardBorderSelected : (p.hasUpdate ? t.sky : t.cardBorder);
                c.DrawRoundedRect(8, y, 240, 23, 6, sel ? t.cardSelected : t.card, border);

                c.BlitSprite16(13, y + 3, PackageSprite(p.id), t);
                c.DrawTextClipped(34, y + 8, 144, p.name.c_str(), t.text, 1);

                // Right status pill
                if (p.hasUpdate)
                {
                    const char* lbl = p.installed ? "UPDATE" : "GET";
                    int pw = c.MeasureText(lbl) + 12;
                    c.DrawRoundedFill(242 - pw, y + 4, pw, 15, 4, t.sky);
                    c.DrawTextCentered(242 - pw / 2, y + 8, lbl, t.accentText, 1);
                }
                else
                {
                    std::string okLbl = !p.latestVersion.empty() ? p.latestVersion : "OK";
                    c.DrawTextRight(240, y + 8, okLbl.c_str(), t.emerald, 1);
                }
            }

            // Bottom Action Bar
            int updCount = CountAvailableUpdates(app);
            bool canNet = app.wifi.IsConnected() && app.fatOk;

            const char* primaryLbl = "A: Reinstall";
            if (!app.pkgs.empty())
            {
                if (!app.pkgs[app.pkgSel].installed) primaryLbl = "A: Install";
                else if (app.pkgs[app.pkgSel].hasUpdate) primaryLbl = "A: Update";
            }

            c.DrawRoundedRect(8, 163, 116, 23, 6, canNet ? t.cardSelected : t.card,
                              canNet ? t.cardBorderSelected : t.cardBorder);
            c.DrawTextCentered(66, 171, primaryLbl, canNet ? t.text : t.textSubtle, 1);

            char allLbl[24];
            if (updCount > 0) std::snprintf(allLbl, sizeof(allLbl), "Y: Update (%d)", updCount);
            else              std::snprintf(allLbl, sizeof(allLbl), "Y: Refresh");

            bool hiAll = canNet && updCount > 0;
            c.DrawRoundedRect(132, 163, 116, 23, 6, hiAll ? t.sky : t.card,
                              hiAll ? t.sky : t.cardBorder);
            c.DrawTextCentered(190, 171, allLbl, hiAll ? t.accentText : (canNet ? t.text : t.textSubtle), 1);
        }
        else
        {
            // Wi-Fi Drop Bottom Screen
            bool running = app.server.IsRunning();
            bool canStart = app.wifi.IsConnected() && app.fatOk;

            uint16_t btnFill = running ? t.rose : (canStart ? t.emerald : t.card);
            uint16_t btnBorder = running ? t.rose : (canStart ? t.emerald : t.cardBorder);
            uint16_t btnTxt = (running || canStart) ? t.accentText : t.textSubtle;

            c.DrawRoundedRect(28, 38, 200, 32, 8, btnFill, btnBorder);
            c.DrawTextCentered(128, 50, running ? "Stop Wi-Fi Drop Server" : "Start Wi-Fi Drop Server", btnTxt, 1);

            c.DrawRoundedRect(14, 80, 228, 76, 8, t.card, t.cardBorder);
            c.DrawText(24, 90,  "How to transfer files:", t.text, 1);
            c.DrawText(24, 105, "1. Join same Wi-Fi on Phone or PC", t.textMuted, 1);
            c.DrawText(24, 118, "2. Scan QR or open http://dsy.local", t.sky, 1);
            c.DrawText(24, 131, "3. Upload/Download ROMs & saves!", t.textMuted, 1);
            c.DrawText(24, 144, "No FTP app required.", t.emerald, 1);

            c.DrawTextCentered(128, 169, "Custom Wi-Fi: /_pico/wifi.txt (optional)", t.textSubtle, 1);
        }

        if (app.menuOpen)
        {
            DrawMenuOverlay(c, app, t);
        }
    }

    // -------------------------------------------------------------------------
    // Actions
    // -------------------------------------------------------------------------
    bool RenderTransferFrame(AppState& app, Canvas& topC, Canvas& botC, const TransferProgress& prog)
    {
        app.otaProg = prog;
        DrawTopScreen(topC, app);
        DrawBottomScreen(botC, app);
        FlushScreens();

        scanKeys();
        uint32_t down = keysDown();
        if (down & KEY_B) return false;
        if (down & KEY_TOUCH)
        {
            touchPosition tp{};
            touchRead(&tp);
            if (Rect{70, 102, 116, 26}.Contains(tp.px, tp.py)) return false;
        }
        return true;
    }

    void RunCheckUpdates(AppState& app, Canvas& topC, Canvas& botC, bool quietIfUpToDate)
    {
        const auto& t = ActiveTheme(app);
        if (!app.wifi.IsConnected())
        {
            ShowToast(app, "Connect Wi-Fi first!", t.rose);
            return;
        }
        if (app.server.IsRunning()) { app.server.Stop(); app.mdns.Stop(); }

        app.otaBusy = true;
        std::string err;
        bool ok = OtaUpdater::FetchManifest(
            app.pkgs,
            [&](const TransferProgress& prog) { return RenderTransferFrame(app, topC, botC, prog); },
            err);
        app.otaBusy = false;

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
            ShowToast(app, "Wi-Fi not connected!", t.rose);
            return;
        }
        if (app.server.IsRunning()) { app.server.Stop(); app.mdns.Stop(); }

        app.otaBusy = true;
        std::string err;
        bool ok = OtaUpdater::DownloadAndInstall(
            app.pkgs[idx],
            [&](const TransferProgress& prog) { return RenderTransferFrame(app, topC, botC, prog); },
            err);
        app.otaBusy = false;

        if (ok)
        {
            ShowToast(app, "Installed " + app.pkgs[idx].name + "!", t.emerald);
        }
        else
        {
            ShowToast(app, err, t.rose);
        }
    }

    void RunUpdateAll(AppState& app, Canvas& topC, Canvas& botC)
    {
        const auto& t = ActiveTheme(app);
        if (!app.wifi.IsConnected())
        {
            ShowToast(app, "Wi-Fi not connected!", t.rose);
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
            app.pkgSel = static_cast<int>(i);
            app.otaBusy = true;
            std::string err;
            bool ok = OtaUpdater::DownloadAndInstall(
                app.pkgs[i],
                [&](const TransferProgress& prog) { return RenderTransferFrame(app, topC, botC, prog); },
                err);
            app.otaBusy = false;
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
                ShowToast(app, "Wait for Wi-Fi first!", t.rose);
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
            app.tab = Tab::Updates;
            RunCheckUpdates(app, topC, botC, false);
        }
        else if (row == 2)
        {
            app.menuOpen = false;
            if (app.server.IsRunning()) { app.server.Stop(); app.mdns.Stop(); }
            app.autoChecked = false;
            app.wifi.StartConnect();
            ShowToast(app, "Reconnecting Wi-Fi...", ActiveTheme(app).gold);
        }
        else if (row == 3)
        {
            app.running = false;
        }
    }

    void HandleInput(AppState& app, uint32_t down, uint32_t rep, bool tapped, int tx, int ty,
                     Canvas& topC, Canvas& botC)
    {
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

        // Top tab bar touch hits
        if (tapped && ty < 25)
        {
            if (Rect{8, 4, 88, 17}.Contains(tx, ty)) { app.tab = Tab::Updates; return; }
            if (Rect{100, 4, 92, 17}.Contains(tx, ty)) { app.tab = Tab::WifiDrop; return; }
            if (Rect{198, 2, 54, 21}.Contains(tx, ty)) { app.menuOpen = true; app.menuSel = 0; return; }
        }

        if (down & (KEY_L | KEY_R))
        {
            app.tab = (app.tab == Tab::Updates) ? Tab::WifiDrop : Tab::Updates;
            return;
        }

        if (!app.fatOk) return;

        if (app.tab == Tab::Updates)
        {
            int n = std::min(5, static_cast<int>(app.pkgs.size()));
            if (n > 0)
            {
                if (rep & KEY_DOWN) app.pkgSel = (app.pkgSel + 1) % n;
                if (rep & KEY_UP)   app.pkgSel = (app.pkgSel - 1 + n) % n;
            }

            if (tapped)
            {
                if (ty >= 30 && ty < 30 + n * 26)
                {
                    int row = (ty - 30) / 26;
                    if (row >= 0 && row < n)
                    {
                        if (row == app.pkgSel) RunInstallPackage(app, row, topC, botC);
                        else app.pkgSel = row;
                    }
                }
                else if (Rect{8, 163, 116, 23}.Contains(tx, ty))
                {
                    RunInstallPackage(app, app.pkgSel, topC, botC);
                }
                else if (Rect{132, 163, 116, 23}.Contains(tx, ty))
                {
                    RunUpdateAll(app, topC, botC);
                }
            }
            if (down & KEY_A) RunInstallPackage(app, app.pkgSel, topC, botC);
            if (down & KEY_Y) RunUpdateAll(app, topC, botC);
            if (down & KEY_X)
            {
                if (!app.wifi.IsConnected()) app.wifi.StartConnect();
                else RunCheckUpdates(app, topC, botC, false);
            }
        }
        else
        {
            if (tapped && Rect{28, 38, 200, 32}.Contains(tx, ty))
            {
                ToggleDropServer(app);
            }
            if (down & KEY_A) ToggleDropServer(app);
            if (down & KEY_X && !app.wifi.IsConnected()) app.wifi.StartConnect();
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

    AppState app;
    app.pkgs = DefaultPackages();

    // Instant splash before SD mount
    topCanvas.Clear(kDarkTheme.bg);
    botCanvas.Clear(kDarkTheme.bg);
    topCanvas.BlitSprite16(120, 74, SpriteId::Cloud, kDarkTheme);
    topCanvas.DrawTextCentered(128, 98, "DS Y Updater", kDarkTheme.text, 1);
    topCanvas.DrawTextCentered(128, 112, "Connecting Wi-Fi...", kDarkTheme.textMuted, 1);
    FlushScreens();

    app.fatOk = fatInitDefault();
    if (app.fatOk)
    {
        SdStorage::InitDrivePrefix();
        app.darkTheme = SdStorage::LoadDarkThemeFromPicoConfig();
        SdStorage::SyncPackagesWithDisk(app.pkgs);
    }

    OtaUpdater::GlobalInit();
    app.wifi.StartConnect();

    while (app.running)
    {
        app.wifi.Update();

        // Auto-fetch updates.json once right after Wi-Fi connects!
        if (app.wifi.IsConnected() && app.fatOk && !app.autoChecked)
        {
            app.autoChecked = true;
            RunCheckUpdates(app, topCanvas, botCanvas, true);
        }

        // Non-blocking poll for mDNS (http://dsy.local) and Browser Wi-Fi Drop when active
        if (app.server.IsRunning() && app.wifi.IsConnected())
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

    // Clean teardown before returning to DS Y Launcher via Pico Loader bootstub
    app.mdns.Stop();
    app.server.Stop();
    OtaUpdater::GlobalCleanup();
    app.wifi.Shutdown();
    return 0;
}
