#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace net
{
    enum class WifiState : uint8_t
    {
        Idle = 0,
        ScanningCustom,
        ScanningList,
        Connecting,
        Connected,
        Failed
    };

    struct ScannedAp
    {
        std::string ssid;
        int rssi = -80;
        uint8_t channel = 1;
        uint8_t security = 0; // 0=OPEN, 1=WEP, 2=WPA, 3=WPA2
        bool compatible = true;
        int rawIndex = -1;
    };

    class WifiManager
    {
    public:
        void StartConnect();
        void StartApScan();
        std::vector<ScannedAp> GetScannedAps() const;
        bool ConnectToScannedAp(int rawIndex, const std::string& password, bool saveToSd = true);

        void Update();
        void Shutdown();

        WifiState GetState() const { return _state; }
        bool IsConnected() const { return _state == WifiState::Connected; }
        bool IsDsiWifi() const { return _dsiMode; }
        int GetWfcSlotCount() const { return _wfcSlots; }
        const std::string& GetIpString() const { return _ipStr; }
        uint32_t GetIpNetOrder() const { return _ipNetOrder; }
        const std::string& GetStatusText() const { return _statusText; }
        const std::string& GetConnectedSsid() const { return _connectedSsid; }
        int GetSignalBars() const;

    private:
        WifiState _state = WifiState::Idle;
        bool _initialized = false;
        bool _dsiMode = false;
        bool _useCustomAp = false;
        int _wfcSlots = 0;
        std::string _customSsid;
        std::string _customPass;
        std::string _connectedSsid;
        std::string _ipStr;
        uint32_t _ipNetOrder = 0;
        std::string _statusText = "Wi-Fi Idle";
        int _frameCounter = 0;

        bool EnsureInitialized();
        void WaitLibraryReady();
    };
}
