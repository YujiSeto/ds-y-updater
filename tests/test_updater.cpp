#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "net/Manifest.h"
#include "net/NdsValidator.h"

using namespace net;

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
    assert(pkgs[2].id == "updater" && pkgs[2].latestVersion == "v1.0.0");
    assert(pkgs[3].id == "pktool" && pkgs[3].latestVersion == "v1.2.0");
    assert(pkgs[4].id == "boxart" && pkgs[4].latestVersion == "v2.4.0");

    // 4. Test real NDS Header CRC-16 validator on compiled DSYCheckpoint.nds
    std::string err;
    assert(NdsValidator::VerifyNdsFile("/Users/yuji/Documents/GitHub/ds-y-checkpoint/DSYCheckpoint.nds", err));

    // Verify corrupted header is rejected cleanly
    std::vector<uint8_t> fake(0x5000, 0x41);
    assert(!NdsValidator::VerifyNdsHeader(fake.data(), fake.size(), err));

    // Verify too-small file is rejected cleanly
    assert(!NdsValidator::VerifyNdsHeader(fake.data(), 1024, err));

    std::printf("ALL DS Y Updater unit tests PASSED (CRC-16 NDS validator, JSON manifest, path sanitizer)!\n");
    return 0;
}
