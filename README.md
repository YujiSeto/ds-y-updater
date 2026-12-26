# DS Y Updater

[![Latest Release](https://img.shields.io/github/v/release/YujiSeto/ds-y-updater?style=for-the-badge&color=4c566a)](https://github.com/YujiSeto/ds-y-updater/releases/latest)
[![GitHub Sponsors](https://img.shields.io/badge/Sponsor-GitHub-ea4aaa?style=for-the-badge&logo=githubsponsors&logoColor=white)](https://github.com/sponsors/YujiSeto)
[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-yujiseto-FFDD00?style=for-the-badge&logo=buymeacoffee&logoColor=black)](https://buymeacoffee.com/yujiseto)

**DS Y Updater** is the minimalist **OTA GitHub Updater & Browser Wi-Fi Drop** companion app for **[DS Y Launcher](https://yujiseto.github.io/ds-y-launcher/)** on **DSpico** flashcards (Nintendo DSi & 3DS family in native DSi WPA2 mode, plus DS/DS Lite with Open/WEP Wi-Fi).

Update your entire DSpico software suite directly on the console over Wi-Fi — **without removing the microSD card!**

---

## Features

- **Native DSi WPA2 Wi-Fi + Built-in Wi-Fi Setup (`dswifi` + `libcurl` + `mbedTLS`):** Auto-connects via your 3DS/DSi System Settings or `/_pico/wifi.txt`, AND includes an **in-app 2.4GHz Wi-Fi Scanner + Touch QWERTY Keyboard** so you can pick your network and save its password directly on the console!
- **Real 32×32 Tool Icons (3×2 Grid):** Reads the real banner icon straight from every installed `.nds` tool (`_picoboot.nds`, `DSYCheckpoint.nds`, `DSYUpdater.nds`, `PKTool.nds`, `TwilightBoxart.nds`) alongside a dedicated **Wi-Fi Setup** tile.
- **1-Tap GitHub Releases OTA Updates:**
  - **DS Y Launcher** (`/_picoboot.nds`)
  - **DS Y Checkpoint** (`/_pico/tools/DSYCheckpoint.nds`)
  - **DS Y Updater** (`/_pico/tools/DSYUpdater.nds` — self-update!)
  - **PKTool** (`/_pico/tools/PKTool.nds`)
  - **TwilightBoxart** (`/_pico/tools/TwilightBoxart.nds`)
- **Bulletproof Atomic Installs + NDS CRC-16 Verification:** Every `.nds` download streams to a temporary `.tmp` file, verifies the official Nintendo DS **Header CRC-16** and ARM9/ARM7 section bounds before replacing the installed file, and supports instant **`B`** cancel without touching your working installation.
- **Built-in DS Box Art Cover Downloader (`Covers` tab):** Scans `/roms` by 4-character GameID (works even on renamed or PT-BR translated ROMs!), downloads box art from **GameTDB** over a single persistent HTTPS Keep-Alive connection, converts on-device using bilinear scaling + **256-color Median-Cut** into exact 13,366-byte `128×96` 8bpp BMPs at `/_pico/covers/nds/<ID>.bmp` (with live thumbnail preview on the top screen!).
- **Built-in Browser Wi-Fi Drop (`http://dsy.local` + QR Code):** Switch to the **`Wi-Fi Drop`** tab, start the embedded HTTP server on port `80`, and either scan the **on-screen QR Code** with your phone camera or open **`http://dsy.local`** (via native RFC 6762 mDNS/Bonjour) or `http://<console-ip>` to upload/download ROMs, `.sav` files, cheats, and tools straight to your DSpico microSD!
- **Minimalist DS Dark / DS Light UI:** Matches **DS Y Launcher** and **DS Y Checkpoint** (auto-inherits your launcher theme from `/_pico/config.json`).

---

## Installation (DSpico / DS Y Launcher)

1. Download **`DSYUpdater.nds`** from the [Latest Release](https://github.com/YujiSeto/ds-y-updater/releases/latest) (or extract the **DS Y Launcher All-in-One SD Pack**).
2. Place `DSYUpdater.nds` inside **`/_pico/tools/`** on your microSD card.
3. Open **DS Y Launcher** → tap the **Tools (`🔧`)** button → launch **DS Y Updater**!

*(Optional: If you prefer specifying a custom Wi-Fi SSID/password instead of using your 3DS/DSi system connection, create `/_pico/wifi.txt` with `SSID=YourNetwork` on line 1 and `PASS=YourPassword` on line 2.)*

---

## Controls

| Input | Action |
|---|---|
| **D-Pad / Stylus** | Select app · Tap tabs (`Updates` / `Wi-Fi Drop`) |
| **L / R** | Switch between **Updates** and **Wi-Fi Drop** |
| **A / Tap** | Install or update selected app · Start/Stop Wi-Fi Drop server |
| **Y** | **Update All** available packages (or refresh if up to date) |
| **X** | Re-check updates / Retry Wi-Fi |
| **B** | Cancel active download safely · Close Menu |
| **SELECT** | Toggle **DS Dark / DS Light** theme live |
| **START** | Open / close **Menu** (Appearance, Check Updates, Reconnect Wi-Fi, Exit to Launcher) |

---

## Building from Source

```bash
# Requires BlocksDS v2.1.0+ + blocksds-libcurl + blocksds-mbedtls
docker run --rm -v "$PWD":/work -w /work skylyrac/blocksds:slim-v2.1.0 sh -c \
  "wf-pacman -Sy --noconfirm blocksds-libcurl blocksds-mbedtls && make -j4"

# Run host unit tests (NDS CRC-16 validator, manifest parser, path sanitizer)
g++ -std=c++17 -Wall -Wextra -O2 -Isource tests/test_updater.cpp -o tests/test_updater && ./tests/test_updater
```

---

## Support the Project

- 💖 **[GitHub Sponsors — @YujiSeto](https://github.com/sponsors/YujiSeto)**
- ☕ **[Buy Me a Coffee — buymeacoffee.com/yujiseto](https://buymeacoffee.com/yujiseto)**

---

## License

Licensed under the **MIT License** (see [LICENSE](LICENSE)).
