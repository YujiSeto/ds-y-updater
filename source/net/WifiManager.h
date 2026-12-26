#pragma once
#include <cstdint>
#include <string>

namespace net
{
    enum class WifiState : uint8_t
    {
        Idle = 0,
        ScanningCustom,
        Connecting,
        Connected,
        Failed
    };

    class WifiManager
    {
    public:
        void StartConnect();
        void Update();
        void Shutdown();

        WifiState GetState() const { return _state; }
        bool IsConnected() const { return _state == WifiState::Connected; }
        bool IsDsiWifi() const { return _dsiMode; }
        const std::string& GetIpString() const { return _ipStr; }
        uint32_t GetIpNetOrder() const { return _ipNetOrder; }
        const std::string& GetStatusText() const { return _statusText; }
        int GetSignalBars() const;

    private:
        WifiState _state = WifiState::Idle;
        bool _initialized = false;
        bool _dsiMode = false;
        bool _useCustomAp = false;
        std::string _customSsid;
        std::string _customPass;
        std::string _ipStr;
        uint32_t _ipNetOrder = 0;
        std::string _statusText = "Wi-Fi Idle";
        int _frameCounter = 0;
    };
}
