#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace net
{
    class NdsValidator
    {
    public:
        // Standard Nintendo DS CRC-16 (CRC-16/MODBUS: poly 0xA001, init 0xFFFF, no final XOR)
        static uint16_t Crc16(const uint8_t* data, size_t len)
        {
            uint16_t crc = 0xFFFF;
            for (size_t i = 0; i < len; ++i)
            {
                crc ^= data[i];
                for (int b = 0; b < 8; ++b)
                {
                    if (crc & 1) crc = static_cast<uint16_t>((crc >> 1) ^ 0xA001);
                    else         crc >>= 1;
                }
            }
            return crc;
        }

        static uint16_t ReadLe16(const uint8_t* p)
        {
            return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
        }

        static uint32_t ReadLe32(const uint8_t* p)
        {
            return static_cast<uint32_t>(p[0]) |
                   (static_cast<uint32_t>(p[1]) << 8) |
                   (static_cast<uint32_t>(p[2]) << 16) |
                   (static_cast<uint32_t>(p[3]) << 24);
        }

        static bool VerifyNdsHeader(const uint8_t* hdr512, uint64_t fileSize, std::string& outErr)
        {
            if (fileSize < 0x4000)
            {
                outErr = "File too small (<16KB)";
                return false;
            }

            uint16_t storedCrc = ReadLe16(hdr512 + 0x15E);
            uint16_t calcCrc   = Crc16(hdr512, 0x15E);
            if (storedCrc != calcCrc)
            {
                outErr = "Invalid NDS Header CRC";
                return false;
            }

            uint32_t arm9Off  = ReadLe32(hdr512 + 0x20);
            uint32_t arm9Size = ReadLe32(hdr512 + 0x2C);
            uint32_t arm7Off  = ReadLe32(hdr512 + 0x30);
            uint32_t arm7Size = ReadLe32(hdr512 + 0x3C);

            if (arm9Size == 0 || arm7Size == 0)
            {
                outErr = "Empty ARM9/ARM7 section";
                return false;
            }
            if (static_cast<uint64_t>(arm9Off) + arm9Size > fileSize ||
                static_cast<uint64_t>(arm7Off) + arm7Size > fileSize)
            {
                outErr = "Truncated NDS binary";
                return false;
            }

            return true;
        }

        static bool VerifyNdsFile(const std::string& path, std::string& outErr)
        {
            FILE* f = std::fopen(path.c_str(), "rb");
            if (!f)
            {
                outErr = "Cannot open downloaded file";
                return false;
            }

            uint8_t hdr[512];
            size_t n = std::fread(hdr, 1, sizeof(hdr), f);
            std::fseek(f, 0, SEEK_END);
            long sz = std::ftell(f);
            std::fclose(f);

            if (n < sizeof(hdr) || sz < 0)
            {
                outErr = "Incomplete NDS header";
                return false;
            }
            return VerifyNdsHeader(hdr, static_cast<uint64_t>(sz), outErr);
        }
    };
}
