# DS Y Updater

[![Latest Release](https://img.shields.io/github/v/release/YujiSeto/ds-y-updater?style=for-the-badge&color=4c566a)](https://github.com/YujiSeto/ds-y-updater/releases/latest)
[![GitHub Sponsors](https://img.shields.io/badge/Sponsor-GitHub-ea4aaa?style=for-the-badge&logo=githubsponsors&logoColor=white)](https://github.com/sponsors/YujiSeto)
[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-yujiseto-FFDD00?style=for-the-badge&logo=buymeacoffee&logoColor=black)](https://buymeacoffee.com/yujiseto)

**DS Y Updater** is the minimalist **All-in-One OTA Updater, DS Box Art Downloader & Browser Wi-Fi Drop** companion app for **[DS Y Launcher](https://yujiseto.github.io/ds-y-launcher/)** on **DSpico** flashcards (Nintendo DSi & 3DS family in native DSi WPA2 mode, plus DS/DS Lite with Open/WEP Wi-Fi).

Update your DSpico suite, download game box art, and transfer ROMs/saves over Wi-Fi — **without ever removing your microSD card!**

---

## Features

- **Unified 3×2 Hub Layout (Zero Tabs):** All 6 core features in one minimalist home screen — **DS Y Launcher**, **DS Y Checkpoint**, **DS Y Updater**, **DS Y PKLab**, **Covers** (Box Art Downloader), and **Wi-Fi Drop** — with real 32×32 NDS banner icons read directly from your installed tools.
- **Smart First-Launch Wi-Fi + Always-Accessible Wi-Fi Pill:** Automatically opens the in-app **2.4GHz Wi-Fi Scanner + D-Pad/Touch QWERTY Keyboard** on first launch if no Wi-Fi is saved (`/_pico/wifi.txt`), then auto-connects silently on every future launch. Tap the top Wi-Fi status pill or press **`X`** anytime to switch networks!
- **1-Tap GitHub Releases OTA Updates + Atomic NDS CRC-16 Verification:**
  - **DS Y Launcher** (`/_picoboot.nds`)
  - **DS Y Checkpoint** (`/_pico/tools/DSYCheckpoint.nds`)
  - **DS Y Updater** (`/_pico/tools/DSYUpdater.nds` — self-update!)
  - **DS Y PKLab** (`/_pico/tools/DSYPKLab.nds`)
  - Streams to `.tmp`, verifies official Nintendo DS **Header CRC-16** and ARM9/ARM7 section bounds before replacing the file, and supports instant **`B`** cancel.
- **Built-in DS Box Art Cover Downloader (Non-Blocking Async Scan):** Scans `/roms` in a background worker thread without freezing, matches every game by its 4-char retail **GameID** (works even on renamed or translated ROMs!), fetches art from **GameTDB** over a single persistent HTTPS Keep-Alive connection, and converts on-device using **256-color Median-Cut** into exact `128×96` 8bpp BMPs (`/_pico/covers/nds/<ID>.bmp`) with live thumbnail preview!
- **Instant Browser Wi-Fi Drop (`http://dsy.local` + QR Code):** Tap **Wi-Fi Drop** or press **`R`** from the Hub to instantly start the embedded HTTP server + RFC 6762 mDNS (`http://dsy.local`) + scannable **QR Code** to upload, download, or safely delete files and folders from your phone or computer — no FTP app required.
- **Built-in Offline SD Explorer (`START` → `Menu` → `SD Explorer`):** Browse folders and files directly on your console (works 100% offline without Wi-Fi!), check free microSD space, quick-jump (`Y`) between `/_pico/tools`, `/_pico`, `/roms`, and `/`, and safely delete obsolete files or folders (`X` with Cancel-by-default confirmation and system-path protection).
- **Minimalist DS Dark / DS Light UI:** Matches **DS Y Launcher** and **DS Y Checkpoint** (auto-inherits your theme from `/_pico/config.json`).

---

## Installation (DSpico / DS Y Launcher)

1. Download **`DSYUpdater.nds`** from the [Latest Release](https://github.com/YujiSeto/ds-y-updater/releases/latest) (or extract the **DS Y Launcher All-in-One SD Pack**).
2. Place `DSYUpdater.nds` inside **`/_pico/tools/`** on your microSD card.
3. Open **DS Y Launcher** → tap the **Tools (`🔧`)** button → launch **DS Y Updater**!

*(Already have DS Y Updater installed? Just open it on your DS/3DS and press **`Y`** to self-update over Wi-Fi!)*

---

## Controls

| Input | Action |
|---|---|
| **D-Pad / Stylus** | Navigate the 3×2 Hub · Tap top Wi-Fi pill or **Menu** |
| **A / Tap** | Install/update selected app · Open **Covers** · Start **Wi-Fi Drop** |
| **Y** | **Update All** apps (or **Wi-Fi Setup** when offline) |
| **X** | Open **Wi-Fi Setup** (in Hub / Wi-Fi Drop) · Rescan `/roms` (in Covers) |
| **R** | Instant jump straight into **Wi-Fi Drop** (`http://dsy.local` + QR) |
| **L** | Instant jump straight into **DS Box Art Covers** |
| **B** | Back to Hub · Cancel active scan or download safely · Close Menu |
| **SELECT** | Toggle **DS Dark / DS Light** theme live |
| **START** | Open / close **Menu** (Appearance, **SD Explorer**, Wi-Fi Setup, Check Updates, Exit to Launcher) |

---

## Building from Source

```bash
# Requires BlocksDS v2.1.0+ + blocksds-libcurl + blocksds-mbedtls
docker run --rm -v "$PWD":/work -w /work skylyrac/blocksds:slim-v2.1.0 sh -c \
  "wf-pacman -Sy --noconfirm blocksds-libcurl blocksds-mbedtls && make -j4"

# Run host unit tests (NDS CRC-16 validator, manifest parser, mDNS, QR V2, GameTDB BMP pipeline)
g++ -std=c++17 -Wall -Wextra -O2 -Isource source/net/CoverImage.cpp tests/test_updater.cpp -o tests/test_updater && ./tests/test_updater
```

---

## Support the Project

- 💖 **[GitHub Sponsors — @YujiSeto](https://github.com/sponsors/YujiSeto)**
- ☕ **[Buy Me a Coffee — buymeacoffee.com/yujiseto](https://buymeacoffee.com/yujiseto)**

---

## License

Licensed under the **MIT License** (see [LICENSE](LICENSE)).
