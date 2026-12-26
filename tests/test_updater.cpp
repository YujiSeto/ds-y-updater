#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "net/Manifest.h"
#include "net/MdnsResponder.h"
#include "net/NdsValidator.h"
#include "ui/QrCode.h"

using namespace net;
using namespace ui;

int main()
{
    // 1. Test semver comparison
    assert(CompareVersions("v1.0.0", "v1.1.1") < 0);
    assert(CompareVersions("v2.1.2", "v2.1.2") == 0);
    assert(CompareVersions("v2.2.0", "v2.1.9") > 0);
    assert(CompareVersions("", "v1.0.0") < 0);

    // 2. Test URL decoding & path sanitization (including traversal protection)
    assert(UrlDecode("Mario%20Kart%20DS.nds") == "Mario Kart DS.nds");
    assert(UrlDecode("Pokemon+HeartGold.sav") == "Pokemon HeartGold.sav");

    std::string clean;
    assert(SanitizeRelPath("/roms/Mario.nds", clean) && clean == "/roms/Mario.nds");
    assert(SanitizeRelPath("///roms//sub/", clean) && clean == "/roms/sub");
    assert(SanitizeRelPath("/", clean) && clean == "/");
    assert(!SanitizeRelPath("/roms/../_picoboot.nds", clean));
    assert(!SanitizeRelPath("..", clean));

    // 3. Test Manifest JSON parser against live updates.json
    std::ifstream ifs("/Users/yuji/Documents/GitHub/ds-y-launcher/website/updates.json");
    assert(ifs.good());
    std::stringstream ss;
    ss << ifs.rdbuf();

    auto pkgs = DefaultPackages();
    int parsed = ParseManifestJson(ss.str(), pkgs);
    assert(parsed == 5);
    assert(pkgs[0].id == "launcher" && pkgs[0].latestVersion == "v2.1.2");
    assert(pkgs[1].id == "checkpoint" && pkgs[1].latestVersion == "v1.1.1");
    assert(pkgs[2].id == "updater");
    assert(pkgs[3].id == "pktool" && pkgs[3].latestVersion == "v1.2.0");
    assert(pkgs[4].id == "boxart" && pkgs[4].latestVersion == "v2.4.0");

    // 4. Test real NDS Header CRC-16 validator on compiled DSYCheckpoint.nds
    std::string err;
    assert(NdsValidator::VerifyNdsFile("/Users/yuji/Documents/GitHub/ds-y-checkpoint/DSYCheckpoint.nds", err));

    std::vector<uint8_t> fake(0x5000, 0x41);
    assert(!NdsValidator::VerifyNdsHeader(fake.data(), fake.size(), err));
    assert(!NdsValidator::VerifyNdsHeader(fake.data(), 1024, err));

    // 5. Test mDNS RFC 6762 query matching & A-record builder for dsy.local
    const uint8_t sampleQuery[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x03, 'D', 'S', 'Y', 0x05, 'l', 'o', 'c', 'a', 'l', 0x00,
        0x00, 0x01, // QTYPE = A
        0x80, 0x01  // QCLASS = IN + QU bit
    };
    bool wantsUnicast = false;
    assert(MdnsPacket::IsMatchingQuery(sampleQuery, sizeof(sampleQuery), "dsy.local", wantsUnicast));
    assert(wantsUnicast == true);

    const uint8_t otherQuery[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x05, 'o', 't', 'h', 'e', 'r', 0x05, 'l', 'o', 'c', 'a', 'l', 0x00,
        0x00, 0x01, 0x00, 0x01
    };
    assert(!MdnsPacket::IsMatchingQuery(otherQuery, sizeof(otherQuery), "dsy.local", wantsUnicast));

    uint8_t ipBytes[4] = {192, 168, 1, 42};
    uint32_t ipNet = 0;
    std::memcpy(&ipNet, ipBytes, 4);
    auto resp = MdnsPacket::BuildAResponse("dsy.local", ipNet, 120);
    assert(resp.size() == 12 + 11 + 10 + 4);
    assert(resp[2] == 0x84 && resp[3] == 0x00); // QR=1, AA=1
    assert(resp[7] == 1);                      // ANCOUNT=1
    assert(resp[resp.size() - 4] == 192 && resp[resp.size() - 1] == 42);

    // 6. Test ISO/IEC 18004 QR Code Version 2 encoder & dump PGM for external Apple Vision scan verification!
    QrCodeV2 qr;
    assert(qr.Encode("http://192.168.1.42"));
    assert(qr.IsValid());
    // Finder top-left center must be dark
    assert(qr.GetModule(3, 3));
    assert(!qr.GetModule(7, 7));

    // Write scaled PGM (with 4-module quiet zone) to /tmp/test_dsy_qr.pgm for Apple Vision decoder check
    {
        const int quiet = 4, scale = 8;
        const int dim = (QrCodeV2::kSize + quiet * 2) * scale;
        FILE* f = std::fopen("/tmp/test_dsy_qr.pgm", "wb");
        assert(f != nullptr);
        std::fprintf(f, "P5\n%d %d\n255\n", dim, dim);
        for (int py = 0; py < dim; ++py)
        {
            int my = py / scale - quiet;
            for (int px = 0; px < dim; ++px)
            {
                int mx = px / scale - quiet;
                uint8_t v = (mx >= 0 && mx < QrCodeV2::kSize && my >= 0 && my < QrCodeV2::kSize && qr.GetModule(mx, my))
                                ? 0 : 255;
                std::fputc(v, f);
            }
        }
        std::fclose(f);
    }

    std::printf("ALL DS Y Updater unit tests PASSED (CRC-16, JSON manifest, mDNS dsy.local, QR V2)!\n");
    return 0;
}
