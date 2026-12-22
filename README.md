# Stremio Native for LG webOS

> *Stremio™ is a trademark of its owner. This project is unofficial and is not affiliated with, endorsed by, or sponsored by Stremio. The name is used only to describe protocol and account compatibility.*

A true native **60 FPS C++17** Stremio client built from the ground up for **LG webOS Smart TVs (ARMv7)** — replacing the sluggish browser-based Chromium web app with direct OpenGL ES 2.0 rendering, native LG `StarfishMediaAPIs` 4K HDR10 / Dolby Vision hardware decoding, and a multiplexed HTTP/2 async networking engine.

You bring your own **Stremio account** and your own **addons**. The app ships with no third-party streaming sources, hosts or indexes nothing, and plays only the media streams returned by the addons configured in your account.

<p align="center">
  <img src="docs/screenshots/home.jpg" alt="Stremio Native Home Screen at 1920x1080 60fps" width="820" />
</p>

---

## Why Native? Stremio Native vs. Official Stremio webOS App

The official Stremio LG TV app runs a React/JavaScript bundle inside webOS's Chromium WebView. On entry-to-mid-range Smart TVs (such as 32-bit ARMv7 NanoCell / UHD models with PowerVR GPUs and limited RAM), DOM layout recalculation, JS garbage collection, and browser compositing frequently cause 15–30 FPS navigation stutter, heavy memory pressure, and sluggish poster loading.

**Stremio Native** eliminates the browser runtime completely:

| Area | Official Stremio (webOS Web App) | **Stremio Native (C++17 / GLES2)** |
|---|---|---|
| **UI Frame Rate** | Often 15–30 FPS during carousel scrolling & sidebar animations | **Locked 60 FPS** at native `1920×1080` (`~1.6–2.3 ms` CPU / `~13.5 ms` GPU frame time, `~74 FPS` uncapped headroom) |
| **Memory Footprint** | ~300–450+ MB (Chromium renderer + V8 heap + DOM) | **~32–36 MB RAM** total (`12` fixed threads, `10–38 MB` byte-budgeted GPU texture LRU) |
| **Rendering Pipeline** | HTML/CSS DOM + WebView compositor | **Direct NanoVG OpenGL ES 2.0** with PowerVR TBDR zero-`discard` shaders & vertical row culling |
| **Image & Metadata Loading** | Browser fetch + main-thread decoding spikes | **Single-thread `curl_multi` HTTP/2 reactor** (up to 24 concurrent downloads on shared TLS sessions) + **fixed-point ARMv7 decoder** (`nice +10`) + **byte-budgeted GPU uploads** |
| **Hero & Carousel Browsing** | Layout shifts, blank artwork flashes while fetching metadata | **Debounced next-title predictive prefetch**, atomic double-buffered artwork swap, and seamless shimmer skeletons (zero layout shift) |
| **Video Playback** | HTML5 `<video>` wrapper | **Direct LG `StarfishMediaAPIs`** hardware pipeline (`4K`, `HDR10`, `Dolby Vision`), transparent GL hole-punching, multi-track audio & scaling controls |
| **Startup Experience** | Blank screen / webOS spinner while Chromium boots | **Instant static webOS `splash.png`** → **60 FPS cinema logo reveal** while parallel account sync & Home catalogs load in the background |
| **Root Required?** | No | **No** (`rootRequired: false`, runs inside the standard webOS sandbox) |

> Measured on real hardware: **LG NanoCell 55NANO77SRA** (`K8LPN`, 32-bit ARMv7, PowerVR BXE-4-32, webOS 25).

---

## Complete Feature Set

### UI & Navigation (1:1 Stremio Theater Feel)
- **Full 10-Foot TV Interface**: Home (with optional rotating **Spotlight / Holofote** banner separated cleanly from the Hero preview), dedicated **Movies** & **Series** boards, **Discover**, **Library**, **Search**, **Addons**, and **Settings**.
- **60 FPS Locked Native Rendering**: Drift-free deadline frame pacer, PowerVR TBDR zero-`discard` GLES2 fragment shader, 1:1 1080p pre-scaled textures (`GL_LINEAR`), and automatic vertical culling of off-screen carousel rows.
- **Zero-Layout-Shift Loading States**: Smooth Cinema shimmer skeletons across Home carousels, Hero metadata enrichment, lazy tail pagination (`skip=N`), Series episodes, Stream lists, Subtitle drawer, and QR login.
- **Cinema Launch Animation**: Seamless 0px handoff from LG webOS's native `splash.png` into a 60 FPS animated Stremio diamond + wordmark reveal that overlaps parallel account sync and Home board loading.
- **Full LG Magic Remote & Keyboard Support**:
  - Instant D-pad navigation with vertical row snapping and floating collapsible sidebar.
  - Native LG Magic Remote pointer hover, click, wheel scroll, and dedicated left/right carousel arrows.
  - Native LG webOS Virtual Keyboard & Magic Remote Voice Input (IME) for Search and URL entry.
  - Hardware media keys (`Play`, `Pause`, `RW`, `FF`, `CH+/CH-`) and color button shortcuts (`Red/Yellow` context menu, `Green` skip intro, `Blue` stats HUD).
- **7 Built-in Themes & 11 Official Languages**: Default Stremio, OLED Black, Midnight, Aurora, Ember, Plum, and Graphite, plus 11 UI locales bundled from `Stremio/stremio-translations` (including full PT-BR metadata enrichment when using localized catalog/meta addons).

### Account, Catalogs & Addons
- **Cloud Account Sync**: Sign in via QR code (`link.stremio.com`) or email/password; syncs your Addon Collection, Continue Watching (with progress bars and remaining time), Library, and watched status across devices.
- **Parallel Cloud Sync**: Fetches user profile, addon collection, and library datastore concurrently on startup.
- **Smart Addon Support**: Works with any Stremio v3 HTTP addon configured in your account — catalog, metadata, stream, and subtitle addons — including dynamic Discover filters (Addon / Type / Catalog / Genre), multi-addon Search, clickable Director & Cast credit search, and in-app Addon install / uninstall / reorder.
- **Library Management**: Filter by type (All / Movies / Series), sort (Last Watched, A–Z, Z–A, Watched, Not Watched), mark movies or individual series episodes watched/unwatched (lossless Stremio watched bitfield sync), and clear Continue Watching progress.

### 4K HDR Hardware Player & Subtitles
- **Native LG `StarfishMediaAPIs` Playback**: Direct hardware-accelerated 4K / HDR10 / Dolby Vision decoding with transparent UI overlay compositing, instant seek bar scrubbing, playback speed control, aspect/scaling modes (`Fit`, `Crop`, `Stretch`, `Original`), and live playback statistics HUD.
- **Multi-Track Audio & Binge-Watching**: Hardware audio track selection with preferred primary/secondary language rules, Skip Intro / Outro button, Next Episode popup countdown, and automatic watch-progress saving back to Stremio cloud.
- **Full External Subtitle Engine**:
  - Automatic subtitle lookup from all user-installed subtitle addons (including OpenSubtitles video hash computation via HTTP range requests).
  - Real-time **Live Subtitle Sync** delay adjustment (`±` offset while watching).
  - Customizable font size, vertical position, text color, outline color, background color & opacity, and preferred language filtering.
- **Optional Remote Streaming Server**: Configurable Stremio Server URL in Settings for local network / NAS setups.
- **Optional Local Control API & Deeplinks (`127.0.0.1:19870`)**: Localhost-only HTTP control API and `stremionative://` launch parameters for on-TV voice assistants and home automation.

<p align="center">
  <img src="docs/screenshots/intro.jpg" alt="Stremio Native 60fps Launch Intro Animation" width="620" />
</p>

---

## Architecture Overview

```text
┌─────────────────────────────────────────────────────────────────────────┐
│  Main UI / GL Thread (60 FPS locked, 1920x1080 GLES2, ~2ms CPU)         │
│  Borealis + NanoVG (PowerVR zero-discard) + StarfishMediaAPIs Player    │
├───────────────────────────────┬─────────────────────────────────────────┤
│  ImageCache Pipeline          │  Stremio Protocol & API Pool            │
│  • 1 curl_multi HTTP/2        │  • 4 persistent worker threads          │
│    reactor (24 streams,       │    (HttpClient::postTask)               │
│    shared DNS + TLS sessions) │  • Shared CURLSH DNS/TLS cache          │
│  • 1 low-priority (nice +10)  │  • Parallel syncCloudAccount()          │
│    fixed-point ARMv7 decoder  │  • Debounced next-title prefetch        │
│    (stb_image + libwebp.so.7) │  • Loopback ControlApi (127.0.0.1)      │
│  • Byte-budgeted GPU uploads  │                                         │
└───────────────────────────────┴─────────────────────────────────────────┘
```

---

## Installation

### Via webOS Homebrew Channel (Recommended)
Install directly from the **webOS Homebrew Channel** repository once listed, or install the `.ipk` from the [GitHub Releases](https://github.com/rafelis1997/stremio-webos-native/releases/latest) page using **webOS Dev Manager** or `ares-install`.

- **No root required** — works on both rooted TVs (Homebrew Channel) and standard LG Developer Mode TVs.
- All user data (`stremio_session.json`, `settings.json`) is stored inside the app's own persistent `/stremio_data` directory and leaves no system hooks or background processes behind on uninstall.

---

## Building from Source

Requires the [openlgtv/buildroot-nc4](https://github.com/openlgtv/buildroot-nc4) ARMv7 cross-toolchain (`~/.webos-sdk`), CMake, Ninja, and Python 3.

1. Clone upstream dependencies into `third_party/`:
   - `third_party/borealis` (`xfangfang/borealis`) and apply our webOS patch:
     ```bash
     git -C third_party/borealis apply ../../patches/borealis-webos.patch
     ```
   - `third_party/SDL-webOS` (`webosbrew/SDL-webOS`) and install ARMv7 `libSDL2` into `deps-arm/`.
2. Configure, compile, and package:
   ```bash
   cmake -B build-arm -G Ninja \
     -DCMAKE_TOOLCHAIN_FILE="$HOME/.webos-sdk/share/buildroot/toolchainfile.cmake" \
     -DCMAKE_BUILD_TYPE=Release
   ninja -C build-arm
   python3 packaging/pack_ipk.py
   ```
3. The resulting `.ipk` and Homebrew Channel `.manifest.json` are generated in `dist/`.

---

## Licenses & Third-Party Components

- **Stremio Native**: GNU General Public License v3.0 ([LICENSE](LICENSE)).
- **Borealis**: Apache-2.0 (`xfangfang/borealis`).
- **SDL-webOS**: zlib License (`webosbrew/SDL-webOS`).
- **Inter Font**: SIL Open Font License 1.1 (`rsms/inter`).
- **Stremio Icons & Translations**: From official `Stremio/stremio-icons` and `Stremio/stremio-translations` repositories.
- **nlohmann/json**, **stb_image**, **qrcodegen**: MIT / Public Domain.
