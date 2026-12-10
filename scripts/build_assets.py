#!/usr/bin/env python3
##
# @file        scripts/build_assets.py
# @brief       Cross-platform brand asset pipeline generating Linux, macOS, C++ SDL2, and web assets.
# @author      John S. Durham
# @date        2026-12-10
# @version     0.2.0-alpha
# @copyright   GNU General Public License v3.0 (GPL-3.0)
# @details     Converts assets/raw/Logo001.* and assets/raw/Icon001.* into Freedesktop hicolor
#              icons (16..512), macOS .icns bundles, embedded C++20 RGBA header (EmbeddedIcon.hpp),
#              GitHub Pages favicons/WebP emblems, and the 1280x640 GitHub social preview card.
##

from __future__ import annotations

import argparse
import base64
from collections import deque
import io
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFont


HICOLOR_SIZES = [16, 24, 32, 48, 64, 128, 256, 512]
ICONSET_SPECS = [
    ("icon_16x16.png", 16),
    ("icon_16x16@2x.png", 32),
    ("icon_32x32.png", 32),
    ("icon_32x32@2x.png", 64),
    ("icon_128x128.png", 128),
    ("icon_128x128@2x.png", 256),
    ("icon_256x256.png", 256),
    ("icon_256x256@2x.png", 512),
    ("icon_512x512.png", 512),
    ("icon_512x512@2x.png", 1024),
]


def find_source(root: Path, candidates: list[str]) -> Path:
    for rel in candidates:
        p = root / rel
        if p.is_file():
            return p
    raise FileNotFoundError(f"Missing required source asset; checked: {', '.join(candidates)}")


def strip_corner_white_bg(img: Image.Image, threshold: int = 232) -> Image.Image:
    """Flood-fill near-white background connected to the 4 outer corners to true alpha=0."""
    rgba = img.convert("RGBA")
    w, h = rgba.size
    px = rgba.load()

    def is_bg(r: int, g: int, b: int, a: int) -> bool:
        if a == 0:
            return True
        return r >= threshold and g >= threshold and b >= threshold

    visited = bytearray(w * h)
    q: deque[tuple[int, int]] = deque()
    for sx, sy in [(0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)]:
        r, g, b, a = px[sx, sy]
        if is_bg(r, g, b, a):
            idx = sy * w + sx
            visited[idx] = 1
            q.append((sx, sy))

    while q:
        x, y = q.popleft()
        px[x, y] = (0, 0, 0, 0)
        for nx, ny in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
            if 0 <= nx < w and 0 <= ny < h:
                idx = ny * w + nx
                if not visited[idx]:
                    r, g, b, a = px[nx, ny]
                    if is_bg(r, g, b, a):
                        visited[idx] = 1
                        q.append((nx, ny))

    # Soften 1-pixel anti-aliased fringe along newly cleared boundary
    for y in range(1, h - 1):
        for x in range(1, w - 1):
            r, g, b, a = px[x, y]
            if a > 0 and r >= 220 and g >= 220 and b >= 220:
                if (
                    px[x - 1, y][3] == 0
                    or px[x + 1, y][3] == 0
                    or px[x, y - 1][3] == 0
                    or px[x, y + 1][3] == 0
                ):
                    px[x, y] = (r, g, b, 64)

    return rgba


def resize_rgba(img: Image.Image, size: int) -> Image.Image:
    return img.resize((size, size), Image.Resampling.LANCZOS)


def write_icns_python(icon_rgba: Image.Image, out_path: Path) -> None:
    """Generates a valid Apple ICNS container directly in Python using PNG-in-ICNS chunks."""
    chunks_spec = [
        (b"ic11", 32),    # 16x16@2x
        (b"ic12", 64),    # 32x32@2x
        (b"ic07", 128),   # 128x128
        (b"ic08", 256),   # 256x256
        (b"ic09", 512),   # 512x512
        (b"ic10", 1024),  # 512x512@2x
    ]
    body = bytearray()
    for ostype, dim in chunks_spec:
        buf = io.BytesIO()
        resize_rgba(icon_rgba, dim).save(buf, format="PNG", optimize=True)
        png_bytes = buf.getvalue()
        body.extend(ostype)
        body.extend(struct.pack(">I", 8 + len(png_bytes)))
        body.extend(png_bytes)

    total_len = 8 + len(body)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with open(out_path, "wb") as fh:
        fh.write(b"icns")
        fh.write(struct.pack(">I", total_len))
        fh.write(body)


def build_icns(icon_rgba: Image.Image, out_path: Path) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    iconutil = shutil.which("iconutil")
    if sys.platform == "darwin" and iconutil:
        with tempfile.TemporaryDirectory() as tmp:
            iconset = Path(tmp) / "OrdnanceComms.iconset"
            iconset.mkdir(parents=True, exist_ok=True)
            for fname, dim in ICONSET_SPECS:
                resize_rgba(icon_rgba, dim).save(iconset / fname, format="PNG")
            res = subprocess.run(
                [iconutil, "-c", "icns", str(iconset), "-o", str(out_path)],
                capture_output=True,
                text=True,
                check=False,
            )
            if res.returncode == 0 and out_path.is_file() and out_path.stat().st_size > 100:
                return
    write_icns_python(icon_rgba, out_path)


def write_embedded_icon_header(icon_rgba: Image.Image, out_path: Path) -> None:
    img64 = resize_rgba(icon_rgba, 64).convert("RGBA")
    raw = img64.tobytes()
    assert len(raw) == 64 * 64 * 4

    lines: list[str] = [
        "/**",
        " * @file        include/ordnance/comms/ui/EmbeddedIcon.hpp",
        " * @brief       Embedded 64x64 RGBA application icon for native SDL2 window/dock decoration.",
        " * @author      John S. Durham",
        " * @date        2026-12-10",
        " * @version     0.2.0-alpha",
        " * @copyright   GNU General Public License v3.0 (GPL-3.0)",
        " *",
        " * @details",
        " * Auto-generated by scripts/build_assets.py from assets/raw/Icon001.png.",
        " * Eliminates external runtime icon file dependencies in GuiApp (SDL_SetWindowIcon).",
        " *",
        " * @see         https://kilodelta8.github.io/OrdnanceComms/",
        " * @ingroup     OrdnanceComms",
        " */",
        "",
        "#pragma once",
        "",
        "#include <cstdint>",
        "",
        "namespace ordnance::comms::ui {",
        "",
        "inline constexpr int kAppIconWidth = 64;",
        "inline constexpr int kAppIconHeight = 64;",
        "inline constexpr uint8_t kAppIconRgba64x64[64 * 64 * 4] = {",
    ]

    for i in range(0, len(raw), 16):
        chunk = raw[i : i + 16]
        hex_vals = ", ".join(f"0x{b:02X}" for b in chunk)
        comma = "," if (i + 16) < len(raw) else ""
        lines.append(f"    {hex_vals}{comma}")

    lines.extend([
        "};",
        "",
        "}  // namespace ordnance::comms::ui",
        "",
    ])

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")


def write_svg_wrapper(icon_256_path: Path, out_svg_path: Path) -> None:
    b64 = base64.b64encode(icon_256_path.read_bytes()).decode("ascii")
    rel = out_svg_path.as_posix()
    if "assets/" in rel:
        rel = rel[rel.index("assets/") :]
    elif "docs/" in rel:
        rel = rel[rel.index("docs/") :]
    svg = f"""<!--
  @file        {rel}
  @brief       Scalable SVG wrapper embedding high-resolution alpha-transparent OrdnanceComms icon.
  @author      John S. Durham
  @date        2026-12-10
  @version     0.2.0-alpha
  @copyright   GNU General Public License v3.0 (GPL-3.0)
  @details     Auto-generated by scripts/build_assets.py from assets/raw/Icon001.png for
               Freedesktop scalable hicolor icon theme and browser SVG fallback.
-->
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256" width="256" height="256" role="img" aria-label="OrdnanceComms">
  <image width="256" height="256" href="data:image/png;base64,{b64}"/>
</svg>
"""
    out_svg_path.parent.mkdir(parents=True, exist_ok=True)
    out_svg_path.write_text(svg, encoding="utf-8")


def load_font(size: int, bold: bool = True) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    candidates = [
        "/System/Library/Fonts/Supplemental/DIN Condensed Bold.ttf" if bold else "/System/Library/Fonts/Menlo.ttc",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf" if bold else "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf" if bold else "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
    ]
    for path in candidates:
        if os.path.isfile(path):
            try:
                return ImageFont.truetype(path, size=size)
            except OSError:
                continue
    return ImageFont.load_default()


def build_social_preview(logo_img: Image.Image, out_path: Path) -> None:
    """Composites a 1280x640 OrdnanceOS tactical grid banner with Logo001 on the left."""
    W, H = 1280, 640
    canvas = Image.new("RGBA", (W, H), (0x12, 0x14, 0x12, 255))
    draw = ImageDraw.Draw(canvas)

    # Tactical olive grid lines
    grid_col = (0x24, 0x2B, 0x1E, 255)
    for x in range(0, W, 64):
        draw.line([(x, 0), (x, H)], fill=grid_col, width=1)
    for y in range(0, H, 64):
        draw.line([(0, y), (W, y)], fill=grid_col, width=1)

    # Outer double tactical frame
    draw.rectangle([16, 16, W - 17, H - 17], outline=(0x4B, 0x53, 0x20, 255), width=3)
    draw.rectangle([24, 24, W - 25, H - 25], outline=(0x55, 0x6B, 0x2F, 255), width=1)

    # Left circular-framed Logo001 emblem (500x500)
    emblem_size = 500
    emblem = resize_rgba(logo_img.convert("RGBA"), emblem_size)
    mask = Image.new("L", (emblem_size, emblem_size), 0)
    mdraw = ImageDraw.Draw(mask)
    mdraw.rounded_rectangle([0, 0, emblem_size - 1, emblem_size - 1], radius=36, fill=255)
    ex, ey = 56, (H - emblem_size) // 2
    canvas.paste(emblem, (ex, ey), mask)
    draw.rounded_rectangle(
        [ex - 2, ey - 2, ex + emblem_size + 1, ey + emblem_size + 1],
        radius=38,
        outline=(0x55, 0x6B, 0x2F, 255),
        width=3,
    )

    # Right typography panel
    tx = 604
    f_kicker = load_font(24, bold=False)
    f_title = load_font(76, bold=True)
    f_sub = load_font(28, bold=True)
    f_meta = load_font(22, bold=False)

    draw.text((tx, 148), "ORDNANCEOS // TACTICAL COMMUNICATIONS", fill=(0xFF, 0xB0, 0x00, 255), font=f_kicker)
    draw.text((tx, 192), "ORDNANCECOMMS", fill=(0xF0, 0xF2, 0xEE, 255), font=f_title)
    draw.rectangle([tx, 286, tx + 600, 291], fill=(0xFF, 0xB0, 0x00, 255))
    draw.text((tx, 314), "UNIFIED MULTI-TRANSPORT TACTICAL ROUTER", fill=(0xD8, 0xDF, 0xD2, 255), font=f_sub)
    draw.text((tx, 354), "ORDNANCEOS  •  v0.2.0-alpha  •  GPL-3.0", fill=(0x9E, 0xAC, 0x95, 255), font=f_meta)

    # Transport pills row
    pills = ["IP MANET", "MESHTASTIC", "MESHCORE", "KILOCW HF"]
    px = tx
    py = 424
    for label in pills:
        pw = 140
        ph = 40
        draw.rounded_rectangle([px, py, px + pw, py + ph], radius=4, fill=(0x23, 0x29, 0x1D, 255), outline=(0x55, 0x6B, 0x2F, 255), width=2)
        draw.text((px + 14, py + 9), label, fill=(0xFF, 0xB0, 0x00, 255), font=load_font(18, bold=True))
        px += pw + 12

    draw.text((tx, 492), "C++20  •  AUTOMATIC PACE FAILOVER  •  STRICT EMCON LOCKOUT", fill=(0x8F, 0x9B, 0x8A, 255), font=load_font(18, bold=False))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.convert("RGB").save(out_path, format="PNG", optimize=True)


def generate_all(root: Path) -> list[Path]:
    logo_src = find_source(root, [
        "assets/raw/Logo001.png",
        "assets/raw/Logo001.jpg",
        "assets/raw/Logo001.jpeg",
        "assets/OrdnanceCommsLogo001.jpeg",
        "assets/OrdnanceCommsLogo001.png",
    ])
    icon_src = find_source(root, [
        "assets/raw/Icon001.png",
        "assets/raw/Icon001.jpg",
        "assets/raw/Icon001.jpeg",
        "assets/icons/OrdnanceCommsAppIcon001.png",
    ])

    logo_img = Image.open(logo_src).convert("RGBA")
    icon_raw = Image.open(icon_src)
    icon_clean = strip_corner_white_bg(icon_raw)

    generated: list[Path] = []

    # 1. Linux Hicolor icon theme set (16..512)
    for sz in HICOLOR_SIZES:
        p = root / f"assets/icons/hicolor/{sz}x{sz}/apps/ordnance-comms.png"
        p.parent.mkdir(parents=True, exist_ok=True)
        resize_rgba(icon_clean, sz).save(p, format="PNG", optimize=True)
        generated.append(p)

    icon_256 = root / "assets/icons/hicolor/256x256/apps/ordnance-comms.png"
    main_icon_png = root / "assets/icons/ordnance-comms.png"
    shutil.copy2(icon_256, main_icon_png)
    generated.append(main_icon_png)

    main_icon_svg = root / "assets/icons/ordnance-comms.svg"
    write_svg_wrapper(icon_256, main_icon_svg)
    generated.append(main_icon_svg)

    # 2. macOS .icns bundle icon
    icns_path = root / "assets/macos/OrdnanceComms.icns"
    build_icns(icon_clean, icns_path)
    generated.append(icns_path)

    # 3. Embedded C++20 64x64 RGBA window icon header
    embedded_hpp = root / "include/ordnance/comms/ui/EmbeddedIcon.hpp"
    write_embedded_icon_header(icon_clean, embedded_hpp)
    generated.append(embedded_hpp)

    # 4. Web & GitHub Pages favicons
    docs_assets = root / "docs/assets"
    docs_assets.mkdir(parents=True, exist_ok=True)

    favicon_ico = docs_assets / "favicon.ico"
    icon_clean.save(favicon_ico, format="ICO", sizes=[(16, 16), (32, 32), (48, 48)])
    generated.append(favicon_ico)

    favicon_32 = docs_assets / "favicon-32x32.png"
    resize_rgba(icon_clean, 32).save(favicon_32, format="PNG", optimize=True)
    generated.append(favicon_32)

    apple_touch = docs_assets / "apple-touch-icon.png"
    resize_rgba(icon_clean, 180).save(apple_touch, format="PNG", optimize=True)
    generated.append(apple_touch)

    docs_app_icon = docs_assets / "app-icon.png"
    shutil.copy2(icon_256, docs_app_icon)
    generated.append(docs_app_icon)

    docs_svg = docs_assets / "ordnance-comms.svg"
    write_svg_wrapper(icon_256, docs_svg)
    generated.append(docs_svg)

    # 5. Repository & README Logo (1024 + 512 PNG & WebP)
    logo_dir = root / "assets/logo"
    logo_dir.mkdir(parents=True, exist_ok=True)

    for suffix, dim in [("", 1024), ("-512", 512)]:
        resized = resize_rgba(logo_img, dim).convert("RGB")
        p_png = logo_dir / f"ordnance-comms-logo{suffix}.png"
        p_webp = logo_dir / f"ordnance-comms-logo{suffix}.webp"
        resized.save(p_png, format="PNG", optimize=True)
        resized.save(p_webp, format="WEBP", quality=90, method=6)
        generated.extend([p_png, p_webp])

    # 6. GitHub Pages Hero Emblem (640x640 PNG & WebP)
    hero_640 = resize_rgba(logo_img, 640).convert("RGB")
    docs_logo_png = docs_assets / "ordnance-comms-logo.png"
    docs_logo_webp = docs_assets / "ordnance-comms-logo.webp"
    hero_640.save(docs_logo_png, format="PNG", optimize=True)
    hero_640.save(docs_logo_webp, format="WEBP", quality=90, method=6)
    generated.extend([docs_logo_png, docs_logo_webp])

    # 7. GitHub Social Preview Card (1280x640)
    social_path = root / "assets/social-preview.png"
    build_social_preview(logo_img, social_path)
    generated.append(social_path)

    return generated


def verify_all(root: Path) -> int:
    errors: list[str] = []

    def check_image(rel: str, expected_w: int, expected_h: int, require_alpha: bool = False) -> None:
        p = root / rel
        if not p.is_file():
            errors.append(f"Missing image: {rel}")
            return
        try:
            with Image.open(p) as im:
                if im.size != (expected_w, expected_h):
                    errors.append(f"Wrong size for {rel}: got {im.size}, expected {(expected_w, expected_h)}")
                if require_alpha and "A" not in im.getbands():
                    errors.append(f"Missing alpha channel on {rel}")
        except Exception as exc:
            errors.append(f"Unreadable image {rel}: {exc}")

    for sz in HICOLOR_SIZES:
        check_image(f"assets/icons/hicolor/{sz}x{sz}/apps/ordnance-comms.png", sz, sz, require_alpha=True)
    check_image("assets/icons/ordnance-comms.png", 256, 256, require_alpha=True)
    check_image("docs/assets/favicon-32x32.png", 32, 32, require_alpha=True)
    check_image("docs/assets/apple-touch-icon.png", 180, 180, require_alpha=True)
    check_image("docs/assets/app-icon.png", 256, 256, require_alpha=True)
    check_image("assets/logo/ordnance-comms-logo.png", 1024, 1024)
    check_image("assets/logo/ordnance-comms-logo.webp", 1024, 1024)
    check_image("assets/logo/ordnance-comms-logo-512.png", 512, 512)
    check_image("assets/logo/ordnance-comms-logo-512.webp", 512, 512)
    check_image("docs/assets/ordnance-comms-logo.png", 640, 640)
    check_image("docs/assets/ordnance-comms-logo.webp", 640, 640)
    check_image("assets/social-preview.png", 1280, 640)

    # Check ICNS magic header
    icns = root / "assets/macos/OrdnanceComms.icns"
    if not icns.is_file() or icns.read_bytes()[:4] != b"icns":
        errors.append("Invalid or missing assets/macos/OrdnanceComms.icns")

    # Check ICO
    ico = root / "docs/assets/favicon.ico"
    if not ico.is_file() or ico.stat().st_size < 100:
        errors.append("Invalid or missing docs/assets/favicon.ico")

    # Check EmbeddedIcon.hpp
    emb = root / "include/ordnance/comms/ui/EmbeddedIcon.hpp"
    if not emb.is_file():
        errors.append("Missing include/ordnance/comms/ui/EmbeddedIcon.hpp")
    else:
        txt = emb.read_text(encoding="utf-8")
        if "kAppIconRgba64x64" not in txt or "@author      John S. Durham" not in txt:
            errors.append("EmbeddedIcon.hpp missing kAppIconRgba64x64 or Doxygen header")

    if errors:
        for e in errors:
            print(f"[FAIL] {e}", file=sys.stderr)
        return 1

    print("[PASS] Verified all OrdnanceComms brand icons, ICNS, favicons, WebP logos, social banner, and EmbeddedIcon.hpp.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="OrdnanceComms brand asset conversion pipeline")
    parser.add_argument("--verify", action="store_true", help="Verify all generated assets exist and match specs")
    args = parser.parse_args()

    root = Path(__file__).resolve().parent.parent
    if args.verify:
        return verify_all(root)

    generated = generate_all(root)
    print(f"[OK] Generated {len(generated)} asset files:")
    for p in generated:
        print(f"  - {p.relative_to(root)}")
    return verify_all(root)


if __name__ == "__main__":
    raise SystemExit(main())
