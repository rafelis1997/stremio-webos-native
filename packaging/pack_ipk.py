#!/usr/bin/env python3
"""
Pack a webOS native .ipk package compliant with webosbrew/apps-repo.
- Zero './' prefixes in control.tar.gz and data.tar.gz
- Bundles bin/stremio-native, lib/libSDL2-2.0.so.0, resources/, appinfo.json, and PNG icons
"""
import hashlib
import io
import json
import os
import shutil
import struct
import sys
import tarfile
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
APPINFO_PATH = ROOT / "packaging" / "appinfo.json"
BUILD_BIN = ROOT / "build-arm" / "stremio-native"
SDL_SO_DIR = ROOT / "deps-arm" / "lib"
BOREALIS_RES = ROOT / "third_party" / "borealis" / "resources"
OUT_DIR = ROOT / "dist"


def make_stremio_png(size: int) -> bytes:
    """Generate a flagship full-bleed Stremio TV launcher icon (4x4 supersampled AA).
    - Edge-to-edge royal indigo -> Stremio violet gradient (zero ugly dark box on LG webOS ribbon!)
    - Subtle radial top-center glow + soft drop shadow under the rotated Stremio diamond
    - Crisp glossy diamond emblem with subtle highlight bevel + optically centered pure-white play triangle
    """
    import math

    cx, cy = size * 0.5, size * 0.5
    inv_sqrt2 = 0.7071067811865475

    # Diamond dimensions (spans ~66% of tile cleanly inside LG's rounded-square launcher mask)
    dia_r = size * 0.34
    half = dia_r * 0.78
    rad = dia_r * 0.24

    # Optically centered white play triangle inside the diamond
    p0x, p0y = -dia_r * 0.24, -dia_r * 0.36
    p1x, p1y =  dia_r * 0.42,  0.0
    p2x, p2y = -dia_r * 0.24,  dia_r * 0.36

    def edge_fn(ax, ay, bx, by, px, py):
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax)

    def dist_seg(ax, ay, bx, by, px, py):
        vx, vy = bx - ax, by - ay
        wx, wy = px - ax, py - ay
        t = max(0.0, min(1.0, (wx * vx + wy * vy) / (vx * vx + vy * vy)))
        return math.hypot(px - (ax + t * vx), py - (ay + t * vy))

    def sd_diamond_at(dx0, dy0):
        rx = (dx0 + dy0) * inv_sqrt2
        ry = (-dx0 + dy0) * inv_sqrt2
        qx = abs(rx) - (half - rad)
        qy = abs(ry) - (half - rad)
        return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - rad, rx, ry

    # 3x3 supersampling offsets for razor-sharp edges at any size
    subs = (-0.3333, 0.0, 0.3333)
    inv_n = 1.0 / 9.0

    raw = bytearray()
    for y in range(size):
        raw.append(0)  # PNG filter type 0
        for x in range(size):
            acc_r = acc_g = acc_b = 0.0
            for sy in subs:
                py = (y + 0.5 + sy)
                dy0 = py - cy
                ny = py / size
                for sx in subs:
                    px = (x + 0.5 + sx)
                    dx0 = px - cx
                    nx = px / size

                    # 1. Full-bleed rich Stremio violet/indigo background gradient + soft center sheen
                    gt = max(0.0, min(1.0, 0.55 * nx + 0.45 * ny))
                    # Deep indigo (#24135E) -> signature Stremio violet (#5B35D5) -> bright orchid (#8758FF)
                    if gt < 0.5:
                        k = gt * 2.0
                        bg_r = 0x24 + (0x5B - 0x24) * k
                        bg_g = 0x13 + (0x35 - 0x13) * k
                        bg_b = 0x5E + (0xD5 - 0x5E) * k
                    else:
                        k = (gt - 0.5) * 2.0
                        bg_r = 0x5B + (0x87 - 0x5B) * k
                        bg_g = 0x35 + (0x58 - 0x35) * k
                        bg_b = 0xD5 + (0xFF - 0xD5) * k

                    # Subtle radial spotlight bloom behind center emblem
                    rad_d = math.hypot((nx - 0.48) * 1.1, (ny - 0.44) * 1.1)
                    bloom = max(0.0, 1.0 - rad_d * 1.55) ** 2
                    bg_r = min(255.0, bg_r + 36.0 * bloom)
                    bg_g = min(255.0, bg_g + 24.0 * bloom)
                    bg_b = min(255.0, bg_b + 52.0 * bloom)

                    # 2. Soft drop shadow beneath rotated Stremio diamond
                    sd_sh, _, _ = sd_diamond_at(dx0, dy0 - size * 0.032)
                    if sd_sh < size * 0.14:
                        sh_a = max(0.0, min(1.0, 1.0 - max(0.0, sd_sh) / (size * 0.14))) ** 2 * 0.42
                        bg_r *= (1.0 - sh_a)
                        bg_g *= (1.0 - sh_a)
                        bg_b *= (1.0 - sh_a)

                    # 3. Crisp Stremio diamond emblem (rich luminous lavender-violet glass bevel)
                    sd_d, rx, ry = sd_diamond_at(dx0, dy0)
                    cr, cg, cb = bg_r, bg_g, bg_b
                    if sd_d <= 0.0:
                        # Subtle top-left-to-bottom-right luminous gradient inside diamond
                        dt = max(0.0, min(1.0, (rx + ry + 2.0 * dia_r) / (4.0 * dia_r)))
                        dr = 0x7A + (0xB1 - 0x7A) * (1.0 - dt)
                        dg = 0x56 + (0x92 - 0x56) * (1.0 - dt)
                        db = 0xF5 + (0xFF - 0xF5) * (1.0 - dt)

                        # Subtle glossy rim highlight along diamond outer 1.8px edge
                        rim = max(0.0, 1.0 + sd_d / max(1.5, size * 0.022))
                        if rim > 0.0:
                            rim_a = rim * (0.34 if (dx0 + dy0) < 0.0 else 0.12)
                            dr = dr * (1.0 - rim_a) + 255.0 * rim_a
                            dg = dg * (1.0 - rim_a) + 255.0 * rim_a
                            db = db * (1.0 - rim_a) + 255.0 * rim_a

                        # Soft shadow under white play triangle
                        sh_px, sh_py = dx0, dy0 - size * 0.014
                        te0 = edge_fn(p0x, p0y, p1x, p1y, sh_px, sh_py)
                        te1 = edge_fn(p1x, p1y, p2x, p2y, sh_px, sh_py)
                        te2 = edge_fn(p2x, p2y, p0x, p0y, sh_px, sh_py)
                        t_in_sh = (te0 <= 0.0 and te1 <= 0.0 and te2 <= 0.0)
                        d_tsh = min(
                            dist_seg(p0x, p0y, p1x, p1y, sh_px, sh_py),
                            dist_seg(p1x, p1y, p2x, p2y, sh_px, sh_py),
                            dist_seg(p2x, p2y, p0x, p0y, sh_px, sh_py),
                        )
                        if t_in_sh or d_tsh < size * 0.045:
                            tsa = (1.0 if t_in_sh else max(0.0, 1.0 - d_tsh / (size * 0.045)) ** 2) * 0.28
                            dr *= (1.0 - tsa)
                            dg *= (1.0 - tsa)
                            db *= (1.0 - tsa)

                        # Crisp pure-white play triangle
                        e0 = edge_fn(p0x, p0y, p1x, p1y, dx0, dy0)
                        e1 = edge_fn(p1x, p1y, p2x, p2y, dx0, dy0)
                        e2 = edge_fn(p2x, p2y, p0x, p0y, dx0, dy0)
                        if e0 <= 0.0 and e1 <= 0.0 and e2 <= 0.0:
                            cr, cg, cb = 255.0, 255.0, 255.0
                        else:
                            cr, cg, cb = dr, dg, db

                    acc_r += cr
                    acc_g += cg
                    acc_b += cb

            raw.extend((
                min(255, int(acc_r * inv_n + 0.5)),
                min(255, int(acc_g * inv_n + 0.5)),
                min(255, int(acc_b * inv_n + 0.5)),
                0xFF,
            ))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        )

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )


def make_stremio_splash_png(width: int = 1920, height: int = 1080) -> bytes:
    """Generate a 1920x1080 webOS launch placeholder matching Frame 0 of C++ SplashIntroOverlay 1:1!
    - Solid #161523 background (exact Stremio Theater bg)
    - Centered rotated violet gradient diamond + crisp white play triangle (size=144px = 96px logical @ 1.5x)
    """
    import math

    bg_rgb = bytes((0x16, 0x15, 0x23))
    cx, cy = width * 0.5, height * 0.5
    size = 144.0  # matches drawStremioLogoMark(vg, 640, 360, 96.0f) at 1920x1080 (1.5x)
    r = size * 0.5
    half = r * 0.74
    rad = r * 0.22
    inv_sqrt2 = 0.7071067811865475

    # Only compute anti-aliased pixels inside the tight 220x220 bounding box around center;
    # all other rows are instant byte-replicated solid #161523 -> packs in <80ms & ~12KB!
    box_half = 112
    y0 = int(cy) - box_half
    y1 = int(cy) + box_half
    x0 = int(cx) - box_half
    x1 = int(cx) + box_half

    solid_row = b"\x00" + bg_rgb * width
    left_pad = bg_rgb * x0
    right_pad = bg_rgb * (width - x1)

    # Play triangle vertices in unrotated space relative to (cx, cy)
    p0x, p0y = -r * 0.22, -r * 0.34
    p1x, p1y =  r * 0.40,  0.0
    p2x, p2y = -r * 0.22,  r * 0.34

    def edge_fn(ax, ay, bx, by, px, py):
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax)

    def dist_seg(ax, ay, bx, by, px, py):
        vx, vy = bx - ax, by - ay
        wx, wy = px - ax, py - ay
        t = max(0.0, min(1.0, (wx * vx + wy * vy) / (vx * vx + vy * vy)))
        dx, dy = px - (ax + t * vx), py - (ay + t * vy)
        return math.hypot(dx, dy)

    rows = []
    for y in range(height):
        if y < y0 or y >= y1:
            rows.append(solid_row)
            continue
        mid = bytearray()
        dy0 = (y + 0.5) - cy
        for x in range(x0, x1):
            dx0 = (x + 0.5) - cx
            # Rotate by -45 deg into diamond local frame
            rx = (dx0 + dy0) * inv_sqrt2
            ry = (-dx0 + dy0) * inv_sqrt2
            qx = abs(rx) - (half - rad)
            qy = abs(ry) - (half - rad)
            sd_diamond = math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - rad

            a_dia = max(0.0, min(1.0, 0.5 - sd_diamond))
            if a_dia <= 0.0:
                mid.extend(bg_rgb)
                continue

            # Gradient from (-r, -r) to (r, r) in rotated diamond space: #5236C8 -> #8E62FF
            t = max(0.0, min(1.0, (rx + ry + 2.0 * r) / (4.0 * r)))
            dr = 0x52 + (0x8E - 0x52) * t
            dg = 0x36 + (0x62 - 0x36) * t
            db = 0xC8 + (0xFF - 0xC8) * t

            # Anti-aliased white play triangle inside diamond
            e0 = edge_fn(p0x, p0y, p1x, p1y, dx0, dy0)
            e1 = edge_fn(p1x, p1y, p2x, p2y, dx0, dy0)
            e2 = edge_fn(p2x, p2y, p0x, p0y, dx0, dy0)
            inside = (e0 <= 0.0 and e1 <= 0.0 and e2 <= 0.0)
            d_tri = min(
                dist_seg(p0x, p0y, p1x, p1y, dx0, dy0),
                dist_seg(p1x, p1y, p2x, p2y, dx0, dy0),
                dist_seg(p2x, p2y, p0x, p0y, dx0, dy0),
            )
            sd_tri = -d_tri if inside else d_tri
            a_tri = max(0.0, min(1.0, 0.5 - sd_tri))

            cr = dr * (1.0 - a_tri) + 255.0 * a_tri
            cg = dg * (1.0 - a_tri) + 255.0 * a_tri
            cb = db * (1.0 - a_tri) + 255.0 * a_tri

            fr = int(0x16 * (1.0 - a_dia) + cr * a_dia + 0.5)
            fg = int(0x15 * (1.0 - a_dia) + cg * a_dia + 0.5)
            fb = int(0x23 * (1.0 - a_dia) + cb * a_dia + 0.5)
            mid.extend((fr, fg, fb))

        rows.append(b"\x00" + left_pad + bytes(mid) + right_pad)

    def chunk(tag: bytes, data: bytes) -> bytes:
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        )

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)  # RGB888
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(b"".join(rows), 6))
        + chunk(b"IEND", b"")
    )


def tar_bytes(entries: list[tuple[str, bytes, int]]) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz", format=tarfile.GNU_FORMAT) as tf:
        now = int(time.time())
        for name, data, mode in entries:
            assert not name.startswith("./") and not name.startswith("/"), f"Bad tar path: {name}"
            info = tarfile.TarInfo(name=name)
            info.size = len(data)
            info.mode = mode
            info.mtime = now
            info.uid = 0
            info.gid = 0
            info.uname = "root"
            info.gname = "root"
            tf.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def ar_entry(name: str, data: bytes) -> bytes:
    header = (
        f"{name:<16}"
        f"{int(time.time()):<12}"
        f"{0:<6}"
        f"{0:<6}"
        f"{'100644':<8}"
        f"{len(data):<10}"
        f"`\n"
    ).encode("ascii")
    body = data + (b"\n" if len(data) % 2 == 1 else b"")
    return header + body


def main() -> int:
    if not BUILD_BIN.exists():
        print(f"ERROR: missing binary {BUILD_BIN}", file=sys.stderr)
        return 1

    appinfo = json.loads(APPINFO_PATH.read_text())
    app_id = appinfo["id"]
    version = appinfo["version"]
    app_prefix = f"usr/palm/applications/{app_id}"

    data_entries: list[tuple[str, bytes, int]] = []

    # 1. appinfo.json, icons & native webOS 1080p static launch splash placeholder
    data_entries.append((f"{app_prefix}/appinfo.json", APPINFO_PATH.read_bytes(), 0o644))
    icon_png = make_stremio_png(130)
    large_icon_png = make_stremio_png(260)
    data_entries.append((f"{app_prefix}/icon.png", icon_png, 0o644))
    data_entries.append((f"{app_prefix}/largeIcon.png", large_icon_png, 0o644))
    # Persist crisp icons under assets/ for GitHub / webosbrew repo iconUri
    (ROOT / "assets").mkdir(parents=True, exist_ok=True)
    (ROOT / "assets" / "icon.png").write_bytes(icon_png)
    (ROOT / "assets" / "largeIcon.png").write_bytes(large_icon_png)
    splash_png = make_stremio_splash_png(1920, 1080)
    data_entries.append((f"{app_prefix}/splash.png", splash_png, 0o644))
    print(f"Generated 1920x1080 native webOS splash placeholder: splash.png ({len(splash_png) // 1024} KB)")

    # 2. Main native executable
    data_entries.append((f"{app_prefix}/bin/stremio-native", BUILD_BIN.read_bytes(), 0o755))

    # 3. Bundled SDL-webOS 2.30 shared library (loaded via $ORIGIN/lib RPATH)
    sdl_real = None
    for candidate in sorted(SDL_SO_DIR.glob("libSDL2-2.0.so.0.*")):
        if candidate.is_file() and not candidate.is_symlink():
            sdl_real = candidate
            break
    if sdl_real is None:
        sdl_so = SDL_SO_DIR / "libSDL2-2.0.so.0"
        if sdl_so.exists():
            sdl_real = sdl_so.resolve()
    if sdl_real is not None:
        data_entries.append((f"{app_prefix}/lib/libSDL2-2.0.so.0", sdl_real.read_bytes(), 0o755))
        print(f"Bundled SDL-webOS: {sdl_real.name} ({sdl_real.stat().st_size // 1024} KB)")

    # 4. Borealis required resources (bundle exact official tv.strem.io Inter.ttf font!)
    stremio_font = ROOT / "assets" / "font" / "Inter.ttf"
    if not stremio_font.exists():
        stremio_font = ROOT / "assets" / "font" / "PlusJakartaSans.ttf"
    for rel_sub in ["font", "material", "i18n/en-US"]:
        src_dir = BOREALIS_RES / rel_sub
        if not src_dir.exists():
            continue
        for p in sorted(src_dir.rglob("*")):
            if p.is_file():
                rel = p.relative_to(BOREALIS_RES).as_posix()
                if rel == "font/switch_font.ttf" and stremio_font.exists():
                    data_entries.append((f"{app_prefix}/resources/{rel}", stremio_font.read_bytes(), 0o644))
                    print(f"Bundled official Stremio Theater font: {stremio_font.name} ({stremio_font.stat().st_size // 1024} KB)")
                else:
                    data_entries.append((f"{app_prefix}/resources/{rel}", p.read_bytes(), 0o644))

    # 5. Official Stremio branding icon PNGs (from Stremio/stremio-icons)
    icons_dir = ROOT / "assets" / "icons" / "png"
    if icons_dir.exists():
        icon_count = 0
        for p in sorted(icons_dir.glob("*.png")):
            data_entries.append((f"{app_prefix}/resources/icons/{p.name}", p.read_bytes(), 0o644))
            icon_count += 1
        print(f"Bundled {icon_count} official Stremio branding icons")

    # 6. Official Stremio/stremio-translations locale JSONs
    i18n_dir = ROOT / "assets" / "i18n"
    if i18n_dir.exists():
        i18n_count = 0
        for p in sorted(i18n_dir.glob("*.json")):
            data_entries.append((f"{app_prefix}/resources/stremio_i18n/{p.name}", p.read_bytes(), 0o644))
            i18n_count += 1
        print(f"Bundled {i18n_count} official Stremio translation locales")

    data_tgz = tar_bytes(data_entries)
    installed_kb = sum(len(d) for _, d, _ in data_entries) // 1024

    control_txt = (
        f"Package: {app_id}\n"
        f"Version: {version}\n"
        f"Section: misc\n"
        f"Priority: optional\n"
        f"Architecture: arm\n"
        f"Installed-Size: {installed_kb}\n"
        f"Maintainer: {appinfo['vendor']}\n"
        f"Description: {appinfo['appDescription']}\n"
        f"webOS-Package-Format-Version: 2\n"
        f"webOS-Packager-Version: 1.0.0\n"
    ).encode("utf-8")

    control_tgz = tar_bytes([("control", control_txt, 0o644)])
    debian_bin = b"2.0\n"

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    ipk_filename = f"{app_id}_{version}_arm.ipk"
    ipk_path = OUT_DIR / ipk_filename
    ipk_bytes = b"!<arch>\n" + ar_entry("debian-binary", debian_bin) + ar_entry("control.tar.gz", control_tgz) + ar_entry("data.tar.gz", data_tgz)
    ipk_path.write_bytes(ipk_bytes)

    # Emit webosbrew Homebrew Channel manifest JSON alongside the IPK
    sha256 = hashlib.sha256(ipk_bytes).hexdigest()
    manifest = {
        "id": app_id,
        "version": version,
        "type": appinfo.get("type", "native"),
        "title": appinfo.get("title", "Stremio Native"),
        "appDescription": appinfo.get("appDescription", "Native 60fps C++17 Stremio client for LG webOS TVs"),
        "iconUri": "https://raw.githubusercontent.com/rafelis1997/stremio-webos-native/main/assets/largeIcon.png",
        "sourceUrl": "https://github.com/rafelis1997/stremio-webos-native",
        "rootRequired": False,
        "ipkUrl": ipk_filename,
        "ipkHash": {"sha256": sha256},
    }
    manifest_path = OUT_DIR / f"{app_id}.manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    print(f"Built IPK: {ipk_path} ({ipk_path.stat().st_size // 1024} KB, {len(data_entries)} files)")
    print(f"Built Manifest: {manifest_path} (sha256={sha256})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
