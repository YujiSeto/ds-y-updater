#include "WifiManager.h"
#include "SdStorage.h"

#include <cstdio>
#include <cstring>
#include <nds.h>
#include <dswifi9.h>
#include <arpa/inet.h>

namespace net
{
    void WifiManager::StartConnect()
    {
        _dsiMode = isDSiMode();
        _ipStr.clear();
        _ipNetOrder = 0;
        _frameCounter = 0;

        if (!_initialized)
        {
            if (!Wifi_InitDefault(INIT_ONLY | WIFI_ATTEMPT_DSI_MODE))
            {
                _state = WifiState::Failed;
                _statusText = "Wi-Fi init failed";
                return;
            }
            _initialized = true;
        }
        else
        {
            Wifi_DisconnectAP();
        }

        _useCustomAp = SdStorage::ReadOptionalWifiConfig(_customSsid, _customPass);
        if (_useCustomAp)
        {
            Wifi_ScanMode();
            _state = WifiState::ScanningCustom;
            _statusText = "Scanning " + _customSsid + "...";
        }
        else
        {
            Wifi_AutoConnect();
            _state = WifiState::Connecting;
            _statusText = _dsiMode ? "Connecting (DSi WPA2)..." : "Connecting (DS WFC)...";
        }
    }

    void WifiManager::Update()
    {
        if (_state == WifiState::Idle || _state == WifiState::Failed)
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
                        if (_customPass.empty())
                            Wifi_ConnectOpenAP(&ap);
                        else
                            Wifi_ConnectSecureAP(&ap, _customPass.c_str(), _customPass.size());

                        _state = WifiState::Connecting;
                        _frameCounter = 0;
                        _statusText = "Joining " + _customSsid + "...";
                        return;
                    }
                }
            }
            // Fallback to system WFC after ~6 seconds if custom AP not found
            if (_frameCounter > 360)
            {
                _useCustomAp = false;
                Wifi_AutoConnect();
                _state = WifiState::Connecting;
                _frameCounter = 0;
                _statusText = "Trying saved Wi-Fi...";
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
                    _statusText = "Acquiring DHCP IP...";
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
                    _statusText = _dsiMode ? "Cannot connect (check 3DS/DSi Wi-Fi)" : "Cannot connect (DS needs Open/WEP)";
                    return;
                default:
                    break;
            }

            if (_frameCounter > 1200) // ~20 seconds timeout
            {
                Wifi_DisconnectAP();
                _state = WifiState::Failed;
                _statusText = "Wi-Fi timeout (check router/2.4GHz)";
            }
        }
        else if (_state == WifiState::Connected)
        {
            if (st == ASSOCSTATUS_DISCONNECTED || st == ASSOCSTATUS_CANNOTCONNECT)
            {
                _state = WifiState::Failed;
                _statusText = "Wi-Fi disconnected";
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
        for (int i = 0; i < 4; ++i) swiWaitForVBlank();
        Wifi_Deinit();
        _initialized = false;
        _state = WifiState::Idle;
    }
}
