#include "WifiManager.h"
#include "SdStorage.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <nds.h>
#include <dswifi9.h>
#include <arpa/inet.h>

namespace net
{
    void WifiManager::WaitLibraryReady()
    {
        for (int i = 0; i < 60 && !Wifi_LibraryModeReady(); ++i)
            cothread_yield_irq(IRQ_VBLANK);
    }

    bool WifiManager::EnsureInitialized()
    {
        if (_initialized) return true;

        _dsiMode = isDSiMode();
        if (!Wifi_InitDefault(INIT_ONLY | WIFI_ATTEMPT_DSI_MODE))
        {
            _state = WifiState::Failed;
            _statusText = "Wi-Fi hardware init failed";
            return false;
        }
        _initialized = true;
        Wifi_InternetMode();
        WaitLibraryReady();
        _wfcSlots = Wifi_GetData(WIFIGETDATA_NUMWFCAPS, 0, nullptr);
        if (_wfcSlots < 0) _wfcSlots = 0;
        return true;
    }

    void WifiManager::StartConnect()
    {
        _ipStr.clear();
        _ipNetOrder = 0;
        _connectedSsid.clear();
        _frameCounter = 0;

        if (!EnsureInitialized()) return;

        Wifi_DisconnectAP();
        Wifi_InternetMode();
        WaitLibraryReady();

        _useCustomAp = SdStorage::ReadOptionalWifiConfig(_customSsid, _customPass);
        if (_useCustomAp)
        {
            Wifi_ScanModeFilter(WSCAN_LIST_AP_ALL);
            _state = WifiState::ScanningCustom;
            _statusText = "Finding " + _customSsid + "...";
            return;
        }

        _wfcSlots = Wifi_GetData(WIFIGETDATA_NUMWFCAPS, 0, nullptr);
        if (_wfcSlots <= 0)
        {
            _state = WifiState::Failed;
            _statusText = "No saved Wi-Fi - Open Wi-Fi Setup";
            return;
        }

        Wifi_AutoConnect();
        _state = WifiState::Connecting;
        _statusText = _dsiMode ? "Connecting (DSi WPA2)..." : "Connecting (DS WFC)...";
    }

    void WifiManager::StartApScan()
    {
        _ipStr.clear();
        _ipNetOrder = 0;
        _frameCounter = 0;

        if (!EnsureInitialized()) return;

        Wifi_DisconnectAP();
        Wifi_InternetMode();
        WaitLibraryReady();
        Wifi_ScanModeFilter(WSCAN_LIST_AP_ALL);
        _state = WifiState::ScanningList;
        _statusText = "Scanning 2.4GHz Wi-Fi...";
    }

    std::vector<ScannedAp> WifiManager::GetScannedAps() const
    {
        std::vector<ScannedAp> list;
        if (!_initialized) return list;

        int num = Wifi_GetNumAP();
        for (int i = 0; i < num; ++i)
        {
            Wifi_AccessPoint ap{};
            if (Wifi_GetAPData(i, &ap) != WIFI_RETURN_OK) continue;
            if (ap.ssid_len == 0 || ap.ssid_len > 32) continue;

            std::string ssid(ap.ssid, ap.ssid_len);
            // Skip hidden/empty or duplicate SSIDs (keep strongest RSSI)
            bool dup = false;
            for (auto& existing : list)
            {
                if (existing.ssid == ssid)
                {
                    if (ap.rssi > existing.rssi)
                    {
                        existing.rssi = ap.rssi;
                        existing.rawIndex = i;
                        existing.channel = ap.channel;
                    }
                    dup = true;
                    break;
                }
            }
            if (dup) continue;

            ScannedAp item;
            item.ssid = ssid;
            item.rssi = ap.rssi;
            item.channel = ap.channel;
            item.security = static_cast<uint8_t>(ap.security_type);
            item.compatible = (ap.flags & WFLAG_APDATA_COMPATIBLE) != 0;
            item.rawIndex = i;
            list.push_back(item);
        }

        std::sort(list.begin(), list.end(), [](const ScannedAp& a, const ScannedAp& b) {
            if (a.compatible != b.compatible) return a.compatible > b.compatible;
            return a.rssi > b.rssi;
        });
        return list;
    }

    bool WifiManager::ConnectToScannedAp(int rawIndex, const std::string& password, bool saveToSd)
    {
        if (!_initialized || rawIndex < 0) return false;
        Wifi_AccessPoint ap{};
        if (Wifi_GetAPData(rawIndex, &ap) != WIFI_RETURN_OK)
        {
            _state = WifiState::Failed;
            _statusText = "AP lost - rescan Wi-Fi";
            return false;
        }

        std::string ssid(ap.ssid, ap.ssid_len);
        if (saveToSd && !ssid.empty())
        {
            SdStorage::SaveWifiConfig(ssid, password);
        }

        _ipStr.clear();
        _ipNetOrder = 0;
        _frameCounter = 0;
        _connectedSsid = ssid;

        int rc = -1;
        if (ap.security_type == AP_SECURITY_OPEN || password.empty())
            rc = Wifi_ConnectOpenAP(&ap);
        else
            rc = Wifi_ConnectSecureAP(&ap, password.c_str(), password.size());

        if (rc != 0)
        {
            _state = WifiState::Failed;
            _statusText = "Invalid password or security";
            return false;
        }

        _state = WifiState::Connecting;
        _statusText = "Joining " + ssid + "...";
        return true;
    }

    void WifiManager::Update()
    {
        if (_state == WifiState::Idle || _state == WifiState::Failed || _state == WifiState::ScanningList)
            return;

        if (_state == WifiState::ScanningCustom)
        {
            ++_frameCounter;
            int num = Wifi_GetNumAP();
            for (int i = 0; i < num; ++i)
            {
                Wifi_AccessPoint ap{};
                if (Wifi_GetAPData(i, &ap) == WIFI_RETURN_OK)
                {
                    if (ap.ssid_len == _customSsid.size() &&
                        std::memcmp(ap.ssid, _customSsid.c_str(), ap.ssid_len) == 0)
                    {
                        ConnectToScannedAp(i, _customPass, false);
                        return;
                    }
                }
            }
            // Fallback to system WFC after ~6 seconds if saved AP not found
            if (_frameCounter > 360)
            {
                _useCustomAp = false;
                if (_wfcSlots > 0)
                {
                    Wifi_AutoConnect();
                    _state = WifiState::Connecting;
                    _frameCounter = 0;
                    _statusText = "Trying console Wi-Fi...";
                }
                else
                {
                    _state = WifiState::Failed;
                    _statusText = _customSsid + " not found (Wi-Fi Setup)";
                }
            }
            return;
        }

        int st = Wifi_AssocStatus();
        if (_state == WifiState::Connecting)
        {
            ++_frameCounter;
            switch (st)
            {
                case ASSOCSTATUS_SEARCHING:
                    _statusText = "Searching Wi-Fi AP...";
                    break;
                case ASSOCSTATUS_AUTHENTICATING:
                    _statusText = "Authenticating...";
                    break;
                case ASSOCSTATUS_ASSOCIATING:
                    _statusText = "Associating...";
                    break;
                case ASSOCSTATUS_ACQUIRINGDHCP:
                    _statusText = "Getting IP (DHCP)...";
                    break;
                case ASSOCSTATUS_ASSOCIATED:
                {
                    u32 ip = Wifi_GetIP();
                    if (ip != 0 && ip != INADDR_NONE)
                    {
                        struct in_addr addr{};
                        addr.s_addr = ip;
                        char ipBuf[32];
                        std::snprintf(ipBuf, sizeof(ipBuf), "%s", inet_ntoa(addr));
                        _ipNetOrder = ip;
                        _ipStr = ipBuf;
                        _state = WifiState::Connected;
                        _statusText = "Connected (" + _ipStr + ")";
                        return;
                    }
                    break;
                }
                case ASSOCSTATUS_CANNOTCONNECT:
                    _state = WifiState::Failed;
                    _statusText = "Cannot connect - Open Wi-Fi Setup";
                    return;
                default:
                    break;
            }

            if (_frameCounter > 1200) // ~20s timeout
            {
                Wifi_DisconnectAP();
                _state = WifiState::Failed;
                _statusText = "Wi-Fi timeout - Open Wi-Fi Setup";
            }
        }
        else if (_state == WifiState::Connected)
        {
            if (st == ASSOCSTATUS_DISCONNECTED || st == ASSOCSTATUS_CANNOTCONNECT)
            {
                _state = WifiState::Failed;
                _statusText = "Wi-Fi lost - Open Wi-Fi Setup";
            }
        }
    }

    int WifiManager::GetSignalBars() const
    {
        if (_state != WifiState::Connected) return 0;
        int rssi = Wifi_GetData(WIFIGETDATA_RSSI, 0, nullptr);
        if (rssi < 0) return 2;
        if (rssi >= 160) return 3;
        if (rssi >= 100) return 2;
        return 1;
    }

    void WifiManager::Shutdown()
    {
        if (!_initialized) return;

        Wifi_DisconnectAP();
        Wifi_DisableWifi();

        // CRITICAL: Wifi_Deinit() returns false until ARM7 finishes stopping Atheros SDIO / NTR Wi-Fi.
        // We MUST loop until Wifi_Deinit() succeeds so ARM7 timers/IRQs are completely torn down
        // before returning to DS Y Launcher via Pico Loader bootstub!
        for (int tries = 0; tries < 180; ++tries)
        {
            cothread_yield_irq(IRQ_VBLANK);
            if (Wifi_Deinit())
                break;
        }

        for (int i = 0; i < 4; ++i)
            cothread_yield_irq(IRQ_VBLANK);

        _initialized = false;
        _state = WifiState::Idle;
    }
}
