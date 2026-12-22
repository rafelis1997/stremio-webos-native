# Stremio Native for LG webOS

> *Stremio™ is a trademark of its owner. This project is unofficial and is not affiliated with, endorsed by, or sponsored by Stremio. The name is used only to describe protocol and account compatibility.*

A true native **60 FPS C++17** Stremio client built specifically for LG webOS Smart TVs (32-bit ARMv7).

Bring your own **Stremio account** and your own **addons**. The app ships with no third-party streaming sources, hosts or indexes nothing, and plays only the media streams returned by the addons configured in your account.

![Stremio Native Home Screen](docs/screenshots/home.jpg)

## Highlights

- **Locked 60 FPS Native UI at 1920×1080**: Built with C++17, [Borealis](https://github.com/xfangfang/borealis) (SDL2-webOS + NanoVG GLES2), and PowerVR TBDR shader optimizations.
- **4K HDR10 / Dolby Vision Hardware Playback**: Direct integration with LG webOS `StarfishMediaAPIs` (`libstarfish-media-pipeline` / `media.operation`), multi-track audio switching, video scaling modes, and zero-overhead transparent video punch-through.
- **Full Stremio Account & Addon Sync**: QR code sign-in (`link.stremio.com`) or email login, cloud Addon Collection sync, Continue Watching & Library sync with watched bitfield support, and per-episode watched tracking.
- **Stremio Theater TV UI**: Home, Movies, Series, Discover (dynamic addon/catalog/genre filters), Library (filter & sort), Search (native LG webOS virtual keyboard + Magic Remote voice input + history), Addons manager, and Settings.
- **HTTP/2 Multiplexed Async Pipeline**: Single-thread `curl_multi` HTTP/2 image reactor (up to 24 concurrent streams on shared TLS sessions), fixed-point ARMv7 image decoder, debounced next-title predictive prefetching, and shimmer loading skeletons.
- **Full Subtitle Engine**: External SRT/VTT subtitles from user-installed subtitle addons, live sync adjustment, customizable size/color/outline/background/position, and 11 UI locales from `Stremio/stremio-translations`.
- **LG Magic Remote & Hardware Keys**: Full D-pad navigation, Magic Remote cursor hover/click/scroll, Play/Pause/RW/FF, colored shortcut buttons, and optional loopback control API (`127.0.0.1:19870`) for local TV automation.
- **Zero Root Required**: Runs inside the standard webOS app sandbox with persistent local data under `/stremio_data` and leaves no system hooks or background daemons behind on uninstall.

## Tested Hardware

- **LG NanoCell 55NANO77SRA** (`K8LPN`, ARMv7, PowerVR BXE-4-32, webOS 25) — locked 60 FPS @ 1920×1080 (~32–36 MB RAM, 12 threads).

## Building from Source

Requires the [openlgtv/buildroot-nc4](https://github.com/openlgtv/buildroot-nc4) ARMv7 cross-toolchain (`~/.webos-sdk`), CMake, Ninja, and Python 3.

1. Clone upstream dependencies into `third_party/`:
   - `third_party/borealis` (`xfangfang/borealis`) and apply `patches/borealis-webos.patch`
   - `third_party/SDL-webOS` (`webosbrew/SDL-webOS`) and install ARMv7 `libSDL2` into `deps-arm/`
2. Configure and build:
   ```bash
   cmake -B build-arm -G Ninja \
     -DCMAKE_TOOLCHAIN_FILE="$HOME/.webos-sdk/share/buildroot/toolchainfile.cmake" \
     -DCMAKE_BUILD_TYPE=Release
   ninja -C build-arm
   python3 packaging/pack_ipk.py
   ```
3. The built `.ipk` and Homebrew Channel `.manifest.json` are output to `dist/`.

## Licenses & Third-Party Components

- **Stremio Native**: GNU General Public License v3.0 ([LICENSE](LICENSE)).
- **Borealis**: Apache-2.0 (`xfangfang/borealis`).
- **SDL-webOS**: zlib License (`webosbrew/SDL-webOS`).
- **Inter Font**: SIL Open Font License 1.1 (`rsms/inter`).
- **Stremio Icons & Translations**: From official `Stremio/stremio-icons` and `Stremio/stremio-translations` repositories.
- **nlohmann/json**, **stb_image**, **qrcodegen**: MIT / Public Domain.
