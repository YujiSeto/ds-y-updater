#include "MdnsResponder.h"

#include <cstring>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

namespace net
{
    namespace
    {
        // Verified directly against lwIP inside BlocksDS libdswifi9.a (lwip_setsockopt IPPROTO_IP table)
        constexpr int kLwipIpAddMembership  = 3;
        constexpr int kLwipIpDropMembership = 4;
        constexpr int kLwipIpMulticastTtl   = 5;
        constexpr uint16_t kMdnsPort        = 5353;

        struct LwipIpMreq
        {
            struct in_addr imr_multiaddr;
            struct in_addr imr_interface;
        };
    }

    bool MdnsResponder::Start(const char* hostName, uint32_t ipNetOrder)
    {
        Stop();
        if (!hostName || !hostName[0] || ipNetOrder == 0 || ipNetOrder == INADDR_NONE)
            return false;

        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return false;

        int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

        struct sockaddr_in bindAddr{};
        bindAddr.sin_family = AF_INET;
        bindAddr.sin_port = htons(kMdnsPort);
        bindAddr.sin_addr.s_addr = INADDR_ANY;

        if (bind(fd, reinterpret_cast<struct sockaddr*>(&bindAddr), sizeof(bindAddr)) < 0)
        {
            closesocket(fd);
            return false;
        }

        // Join mDNS multicast group 224.0.0.251 via lwIP IGMPv2
        LwipIpMreq mreq{};
        mreq.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
        mreq.imr_interface.s_addr = INADDR_ANY;
        setsockopt(fd, IPPROTO_IP, kLwipIpAddMembership, &mreq, sizeof(mreq));

        uint8_t ttl = 255;
        setsockopt(fd, IPPROTO_IP, kLwipIpMulticastTtl, &ttl, sizeof(ttl));

        unsigned long nb = 1;
        ioctl(fd, FIONBIO, &nb);

        _fd = fd;
        _hostName = hostName;
        _ipNetOrder = ipNetOrder;
        _announceTicks = 0;

        // Send initial unsolicited announcement so phones/computers cache dsy.local right away
        SendAnnouncement();
        return true;
    }

    void MdnsResponder::Stop()
    {
        if (_fd >= 0)
        {
            LwipIpMreq mreq{};
            mreq.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
            mreq.imr_interface.s_addr = INADDR_ANY;
            setsockopt(_fd, IPPROTO_IP, kLwipIpDropMembership, &mreq, sizeof(mreq));
            closesocket(_fd);
            _fd = -1;
        }
    }

    void MdnsResponder::SendAnnouncement()
    {
        if (_fd < 0) return;
        auto resp = MdnsPacket::BuildAResponse(_hostName.c_str(), _ipNetOrder, 120);
        struct sockaddr_in mcast{};
        mcast.sin_family = AF_INET;
        mcast.sin_port = htons(kMdnsPort);
        mcast.sin_addr.s_addr = inet_addr("224.0.0.251");
        sendto(_fd, resp.data(), resp.size(), 0,
               reinterpret_cast<const struct sockaddr*>(&mcast), sizeof(mcast));
    }

    void MdnsResponder::Poll()
    {
        if (_fd < 0) return;

        // Periodically refresh mDNS announcement (~every 20s at 60fps)
        if (++_announceTicks >= 1200)
        {
            _announceTicks = 0;
            SendAnnouncement();
        }

        // Process up to 4 queued mDNS packets per frame (non-blocking)
        uint8_t buf[512];
        for (int iter = 0; iter < 4; ++iter)
        {
            struct sockaddr_in src{};
            socklen_t srcLen = sizeof(src);
            int n = recvfrom(_fd, buf, sizeof(buf), 0,
                             reinterpret_cast<struct sockaddr*>(&src), &srcLen);
            if (n <= 0) break;

            bool wantsUnicast = false;
            if (MdnsPacket::IsMatchingQuery(buf, static_cast<size_t>(n), _hostName.c_str(), wantsUnicast))
            {
                auto resp = MdnsPacket::BuildAResponse(_hostName.c_str(), _ipNetOrder, 120);

                // Always respond to multicast 224.0.0.251:5353
                struct sockaddr_in mcast{};
                mcast.sin_family = AF_INET;
                mcast.sin_port = htons(kMdnsPort);
                mcast.sin_addr.s_addr = inet_addr("224.0.0.251");
                sendto(_fd, resp.data(), resp.size(), 0,
                       reinterpret_cast<const struct sockaddr*>(&mcast), sizeof(mcast));

                // Also unicast directly to requester if QU bit was set or non-5353 source port
                if (wantsUnicast || ntohs(src.sin_port) != kMdnsPort)
                {
                    sendto(_fd, resp.data(), resp.size(), 0,
                           reinterpret_cast<const struct sockaddr*>(&src), srcLen);
                }
            }
        }
    }
}
