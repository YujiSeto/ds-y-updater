#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace net
{
    // Pure RFC 6762 mDNS packet helpers (host-testable, zero NDS dependency)
    class MdnsPacket
    {
    public:
        // Checks if a raw DNS query packet asks for `hostName` (e.g. "dsy.local") with type A (1) or ANY (255).
        // Sets outWantsUnicast = true if RFC 6762 QU bit (0x8000) is set on QCLASS.
        static bool IsMatchingQuery(const uint8_t* pkt, size_t len, const char* hostName, bool& outWantsUnicast)
        {
            outWantsUnicast = false;
            if (!pkt || len < 12) return false;

            uint16_t flags   = ReadBe16(pkt + 2);
            uint16_t qdcount = ReadBe16(pkt + 4);
            // Must be standard query (QR == 0, Opcode == 0) with at least 1 question
            if ((flags & 0xF800u) != 0 || qdcount == 0) return false;

            size_t pos = 12;
            for (uint16_t q = 0; q < qdcount && pos < len; ++q)
            {
                std::string name;
                if (!ReadDomainName(pkt, len, pos, name)) return false;
                if (pos + 4 > len) return false;

                uint16_t qtype  = ReadBe16(pkt + pos);
                uint16_t qclass = ReadBe16(pkt + pos + 2);
                pos += 4;

                bool matchType  = (qtype == 1u || qtype == 255u);
                bool matchClass = ((qclass & 0x7FFFu) == 1u || (qclass & 0x7FFFu) == 255u);
                if (matchType && matchClass && EqualsIgnoreCase(name, hostName))
                {
                    outWantsUnicast = (qclass & 0x8000u) != 0;
                    return true;
                }
            }
            return false;
        }

        // Builds an RFC 6762 mDNS A-record response for `hostName` -> IPv4 (network byte order `ipNetOrder`).
        static std::vector<uint8_t> BuildAResponse(const char* hostName, uint32_t ipNetOrder, uint32_t ttlSec = 120)
        {
            std::vector<uint8_t> out;
            out.reserve(64);

            // Header (12 bytes): ID=0, Flags=0x8400 (QR=1, AA=1), QD=0, AN=1, NS=0, AR=0
            PushBe16(out, 0x0000);
            PushBe16(out, 0x8400);
            PushBe16(out, 0x0000);
            PushBe16(out, 0x0001);
            PushBe16(out, 0x0000);
            PushBe16(out, 0x0000);

            // Encode domain labels (e.g. "dsy.local" -> \x03dsy\x05local\x00)
            const char* p = hostName;
            while (*p)
            {
                const char* dot = std::strchr(p, '.');
                size_t l = dot ? static_cast<size_t>(dot - p) : std::strlen(p);
                if (l > 0 && l <= 63)
                {
                    out.push_back(static_cast<uint8_t>(l));
                    for (size_t i = 0; i < l; ++i)
                        out.push_back(static_cast<uint8_t>(p[i]));
                }
                if (!dot) break;
                p = dot + 1;
            }
            out.push_back(0x00);

            // TYPE = A (1), CLASS = IN + cache-flush (0x8001), TTL, RDLENGTH = 4, IPv4 bytes
            PushBe16(out, 0x0001);
            PushBe16(out, 0x8001);
            PushBe32(out, ttlSec);
            PushBe16(out, 0x0004);

            const uint8_t* ipBytes = reinterpret_cast<const uint8_t*>(&ipNetOrder);
            out.push_back(ipBytes[0]);
            out.push_back(ipBytes[1]);
            out.push_back(ipBytes[2]);
            out.push_back(ipBytes[3]);
            return out;
        }

    private:
        static uint16_t ReadBe16(const uint8_t* p)
        {
            return static_cast<uint16_t>((p[0] << 8) | p[1]);
        }

        static void PushBe16(std::vector<uint8_t>& v, uint16_t val)
        {
            v.push_back(static_cast<uint8_t>((val >> 8) & 0xFF));
            v.push_back(static_cast<uint8_t>(val & 0xFF));
        }

        static void PushBe32(std::vector<uint8_t>& v, uint32_t val)
        {
            v.push_back(static_cast<uint8_t>((val >> 24) & 0xFF));
            v.push_back(static_cast<uint8_t>((val >> 16) & 0xFF));
            v.push_back(static_cast<uint8_t>((val >> 8) & 0xFF));
            v.push_back(static_cast<uint8_t>(val & 0xFF));
        }

        static bool EqualsIgnoreCase(const std::string& a, const char* b)
        {
            size_t blen = std::strlen(b);
            if (a.size() != blen) return false;
            for (size_t i = 0; i < blen; ++i)
            {
                char ca = a[i];
                char cb = b[i];
                if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
                if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
                if (ca != cb) return false;
            }
            return true;
        }

        static bool ReadDomainName(const uint8_t* pkt, size_t len, size_t& ioPos, std::string& outName)
        {
            outName.clear();
            size_t pos = ioPos;
            bool jumped = false;
            int guard = 0;

            while (pos < len && ++guard < 64)
            {
                uint8_t b = pkt[pos];
                if (b == 0)
                {
                    if (!jumped) ioPos = pos + 1;
                    return true;
                }
                if ((b & 0xC0u) == 0xC0u)
                {
                    if (pos + 1 >= len) return false;
                    uint16_t ptr = static_cast<uint16_t>(((b & 0x3Fu) << 8) | pkt[pos + 1]);
                    if (ptr >= len) return false;
                    if (!jumped)
                    {
                        ioPos = pos + 2;
                        jumped = true;
                    }
                    pos = ptr;
                    continue;
                }
                if (b > 63 || pos + 1 + b > len) return false;
                if (!outName.empty()) outName.push_back('.');
                outName.append(reinterpret_cast<const char*>(pkt + pos + 1), b);
                pos += 1 + b;
            }
            return false;
        }
    };

    class MdnsResponder
    {
    public:
        bool Start(const char* hostName, uint32_t ipNetOrder);
        void Stop();
        void Poll();
        bool IsRunning() const { return _fd >= 0; }
        const std::string& GetHostName() const { return _hostName; }

    private:
        int _fd = -1;
        std::string _hostName = "dsy.local";
        uint32_t _ipNetOrder = 0;
        int _announceTicks = 0;

        void SendAnnouncement();
    };
}
