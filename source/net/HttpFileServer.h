#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace net
{
    struct DropTransferState
    {
        bool active = false;
        bool isUpload = true;
        std::string fileName;
        uint64_t doneBytes = 0;
        uint64_t totalBytes = 0;
    };

    // Called during large uploads/downloads so the DS UI can redraw progress; return false to abort
    using DropProgressCb = std::function<bool(const DropTransferState&)>;

    class HttpFileServer
    {
    public:
        bool Start(uint16_t port = 80);
        void Stop();
        bool IsRunning() const { return _listenFd >= 0; }
        uint16_t GetPort() const { return _port; }

        // Non-blocking poll (call once per frame when server is active)
        void Poll(DropProgressCb onProgress);

        const std::string& GetLastEvent() const { return _lastEvent; }
        uint32_t GetUploadCount() const { return _uploads; }
        uint32_t GetDownloadCount() const { return _downloads; }

    private:
        int _listenFd = -1;
        uint16_t _port = 80;
        std::string _lastEvent = "Ready for browser connections";
        uint32_t _uploads = 0;
        uint32_t _downloads = 0;

        void HandleClient(int clientFd, DropProgressCb onProgress);
        void SendAll(int fd, const void* data, size_t len);
        void SendTextResponse(int fd, int code, const char* status, const char* contentType, const std::string& body);
        void HandleList(int fd, const std::string& dirParam);
        void HandleDownload(int fd, const std::string& pathParam, DropProgressCb onProgress);
        void HandleUpload(int fd, const std::string& dirParam, const std::string& nameParam,
                          uint64_t contentLen, const uint8_t* preRead, size_t preReadLen, DropProgressCb onProgress);
        void HandleDelete(int fd, const std::string& pathParam);
        void HandleMkdir(int fd, const std::string& pathParam);
    };
}
