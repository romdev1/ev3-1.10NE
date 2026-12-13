#!/usr/bin/env python3
"""
Generate EV3 1.10NE graphics (.xbm / .rgf), Songs.rbf bytecode launcher,
and patch Brick Info.rbf to display the full 'V1.10NE' firmware version.
"""
import pathlib
import struct

ROOT = pathlib.Path(__file__).resolve().parents[1]

# Crisp custom 7x11 uppercase/lowercase/digit pixel font for "A new era for EV3"
# Designed specifically to fit 160x15 pixels cleanly with bold legible strokes!
FONT_11 = {
    'A': [
        "  ###  ",
        " ## ## ",
        "##   ##",
        "##   ##",
        "#######",
        "#######",
        "##   ##",
        "##   ##",
        "##   ##",
        "##   ##",
        "       ",
    ],
    'E': [
        "#######",
        "#######",
        "##     ",
        "##     ",
        "###### ",
        "###### ",
        "##     ",
        "##     ",
        "#######",
        "#######",
        "       ",
    ],
    'V': [
        "##   ##",
        "##   ##",
        "##   ##",
        "##   ##",
        "##   ##",
        "##   ##",
        " ## ## ",
        " ## ## ",
        "  ###  ",
        "   #   ",
        "       ",
    ],
    '3': [
        "###### ",
        "#######",
        "     ##",
        "     ##",
        "  #### ",
        "  #### ",
        "     ##",
        "     ##",
        "#######",
        "###### ",
        "       ",
    ],
    'n': [
        "       ",
        "       ",
        "       ",
        "## ### ",
        "#######",
        "##   ##",
        "##   ##",
        "##   ##",
        "##   ##",
        "##   ##",
        "       ",
    ],
    'e': [
        "       ",
        "       ",
        "       ",
        " ##### ",
        "##   ##",
        "#######",
        "#######",
        "##     ",
        "##   ##",
        " ##### ",
        "       ",
    ],
    'w': [
        "       ",
        "       ",
        "       ",
        "##   ##",
        "##   ##",
        "## # ##",
        "## # ##",
        "#######",
        "### ###",
        "##   ##",
        "       ",
    ],
    'r': [
        "       ",
        "       ",
        "       ",
        "## ### ",
        "###  ##",
        "##     ",
        "##     ",
        "##     ",
        "##     ",
        "##     ",
        "       ",
    ],
    'a': [
        "       ",
        "       ",
        "       ",
        " ##### ",
        "##   ##",
        "  #####",
        " ##  ##",
        "##   ##",
        "##  ###",
        " #### #",
        "       ",
    ],
    'f': [
        "   ####",
        "  #####",
        "  ##   ",
        "###### ",
        "###### ",
        "  ##   ",
        "  ##   ",
        "  ##   ",
        "  ##   ",
        "  ##   ",
        "       ",
    ],
    'o': [
        "       ",
        "       ",
        "       ",
        " ##### ",
        "#######",
        "##   ##",
        "##   ##",
        "##   ##",
        "#######",
        " ##### ",
        "       ",
    ],
    ' ': [
        "    ",
        "    ",
        "    ",
        "    ",
        "    ",
        "    ",
        "    ",
        "    ",
        "    ",
        "    ",
        "    ",
    ],
}


def render_banner_160x15(text: str):
    width, height = 160, 15
    grid = [[0] * width for _ in range(height)]

    # Measure total text width (1px spacing between glyphs)
    glyphs = [FONT_11[ch] for ch in text]
    total_w = sum(len(g[0]) for g in glyphs) + (len(glyphs) - 1) * 1
    x0 = max(0, (width - total_w) // 2)
    y0 = 2  # Center 11px tall text vertically in 15px (top 2, bottom 2)

    x = x0
    for g in glyphs:
        gw = len(g[0])
        for ry, row in enumerate(g):
            for rx, ch in enumerate(row):
                if ch == '#' and 0 <= x + rx < width and 0 <= y0 + ry < height:
                    grid[y0 + ry][x + rx] = 1
        x += gw + 1

    # Pack 1bpp LSB-first (EV3 XBM / RGF exact format)
    stride = (width + 7) // 8
    raw = bytearray(stride * height)
    for y in range(height):
        for bx in range(width):
            if grid[y][bx]:
                raw[y * stride + (bx >> 3)] |= (1 << (bx & 7))
    return width, height, bytes(raw), grid


def format_xbm(name: str, width: int, height: int, raw: bytes) -> str:
    lines = [
        f"#define {name}_width {width}",
        f"#define {name}_height {height}",
        f"static char {name}_bits[] = {{",
    ]
    for i in range(0, len(raw), 12):
        chunk = raw[i:i + 12]
        hex_str = ", ".join(f"0x{b:02X}" for b in chunk)
        lines.append(f"  {hex_str},")
    lines.append("};")
    lines.append("")
    return "\n".join(lines)


def make_songs_icon_rgf() -> bytes:
    # 24x12 pixel-art double beamed musical note icon (matching Port View icon.rgf size=38)
    art = [
        "          ############  ",
        "          ############  ",
        "          ##        ##  ",
        "          ##        ##  ",
        "          ##        ##  ",
        "          ##        ##  ",
        "      ######    ######  ",
        "     #######   #######  ",
        "     #######   #######  ",
        "      #####     #####   ",
        "                        ",
        "                        ",
    ]
    w, h = 24, 12
    stride = (w + 7) // 8
    raw = bytearray(stride * h)
    for y in range(h):
        for x in range(w):
            if art[y][x] == '#':
                raw[y * stride + (x >> 3)] |= (1 << (x & 7))
    return bytes([w, h]) + bytes(raw)


def make_songs_rbf(cmd_path: str) -> bytes:
    """
    Build a valid EV3 .rbf bytecode program that launches the native ARM
    `/home/root/lms2012/sys/ne_songs` player via opSYSTEM.

    Bytecode sequence (verified against lms2012/source/bytecodes.h & pxt.lms):
      0x82 0x10 0x01              : opUI_WRITE(SCREEN_BLOCK=16, LC0(1))
      0x60 0x80 <cmd>\0 0x40      : opSYSTEM(LCS(cmd), LV0(0))
      0x82 0x10 0x00              : opUI_WRITE(SCREEN_BLOCK=16, LC0(0))
      0x84 0x00                   : opUI_DRAW(UPDATE=0x00)
      0x0A                        : opOBJECT_END

    Header (16 bytes IMGHEAD + 12 bytes OBJHEAD = 28 bytes):
      "LEGO", u32 ImageSize, u16 VersionInfo (110 = 1.10), u16 NumObjects (1), u32 GlobalBytes (0)
      OBJHEAD: u32 OffsetToInstructions (28), u16 Owner (0), u16 TriggerCount (0), u32 LocalBytes (4)
    """
    code = bytearray()
    # UI_WRITE(SCREEN_BLOCK=16, 1)
    code += bytes([0x82, 0x10, 0x01])
    # opSYSTEM(LCS(cmd_path), LV0(0))
    code += bytes([0x60, 0x80]) + cmd_path.encode('ascii') + bytes([0x00, 0x40])
    # UI_WRITE(SCREEN_BLOCK=16, 0)
    code += bytes([0x82, 0x10, 0x00])
    # UI_DRAW(UPDATE)
    code += bytes([0x84, 0x00])
    # OBJECT_END
    code += bytes([0x0A])

    total_size = 16 + 12 + len(code)
    img_head = struct.pack('<4sIHHI', b'LEGO', total_size, 110, 1, 0)
    obj_head = struct.pack('<IHHI', 28, 0, 0, 4)
    return img_head + obj_head + bytes(code)


def main():
    w, h, raw, grid = render_banner_160x15("A new era for EV3")
    print(f"Generated 160x15 banner ({len(raw)} bytes):")
    for row in grid:
        print("".join("#" if px else "." for px in row))

    # 1. Write mindstorms.xbm & mindstorms.rgf everywhere used
    xbm_text = format_xbm("mindstorms", w, h, raw)
    rgf_bytes = bytes([w, h]) + raw
    assert len(rgf_bytes) == 302

    for p in [
        ROOT / "c_ui/source/mindstorms.xbm",
        ROOT / "lmssrc/c_ui/c_ui/mindstorms.xbm",
    ]:
        p.write_text(xbm_text, encoding="ascii")
        print("Wrote", p)

    for p in [
        ROOT / "lms2012/Linux_AM1808/sys/ui/mindstorms.rgf",
        ROOT / "lms2012/Linux_X86/sys/ui/mindstorms.rgf",
        ROOT / "lmssrc/ui/ui/mindstorms.rgf",
    ]:
        p.write_bytes(rgf_bytes)
        print("Wrote", p)

    # 2. Create Songs app (icon.rgf + Songs.rbf) in apps/Songs/ and sys/ne_apps/Songs/
    icon_bytes = make_songs_icon_rgf()
    songs_rbf = make_songs_rbf("/home/root/lms2012/sys/ne_songs")

    for base in [
        ROOT / "lms2012/Linux_AM1808/apps/Songs",
        ROOT / "lms2012/Linux_AM1808/sys/ne_apps/Songs",
    ]:
        base.mkdir(parents=True, exist_ok=True)
        (base / "icon.rgf").write_bytes(icon_bytes)
        (base / "Songs.rbf").write_bytes(songs_rbf)
        print("Wrote Songs app files in", base, f"(icon={len(icon_bytes)}B, rbf={len(songs_rbf)}B)")

    # 3. Create built-in public-domain RTTTL demo songs
    builtin_dir = ROOT / "lms2012/Linux_AM1808/sys/ne_songs_builtin"
    builtin_dir.mkdir(parents=True, exist_ok=True)
    demos = {
        "OdeToJoy.rtttl": (
            "OdeToJoy:d=4,o=5,b=140:"
            "e,e,f,g,g,f,e,d,c,c,d,e,e.,8d,2d,"
            "e,e,f,g,g,f,e,d,c,c,d,e,d.,8c,2c,"
            "d,d,e,c,d,8e,8f,e,c,d,8e,8f,e,d,c,d,2g4,"
            "e,e,f,g,g,f,e,d,c,c,d,e,d.,8c,2c\n"
        ),
        "FurElise.rtttl": (
            "FurElise:d=16,o=5,b=125:"
            "e6,d#6,e6,d#6,e6,b,d6,c6,4a,p,c,e,a,4b,p,e,g#,b,4c6,p,e,"
            "e6,d#6,e6,d#6,e6,b,d6,c6,4a,p,c,e,a,4b,p,e,c6,b,4a\n"
        ),
        "EV3Fanfare.rtttl": (
            "EV3Fanfare:d=8,o=5,b=150:"
            "c,e,g,4c6,g,4c6,p,d,f,a,4d6,a,4d6,p,e,g,b,4e6,4c6,2g6\n"
        ),
    }
    for fname, content in demos.items():
        (builtin_dir / fname).write_text(content, encoding="ascii")
        print("Wrote demo song", builtin_dir / fname)

    # 4. Patch Brick Info.rbf so UI_READ(GET_FW_VERS, 7, Text) -> UI_READ(GET_FW_VERS, 16, Text)
    for rbf_path in [
        ROOT / "lms2012/Linux_AM1808/tools/Brick Info/Brick Info.rbf",
        ROOT / "lms2012/Linux_X86/tools/Brick Info/Brick Info.rbf",
        ROOT / "lmssrc/Brick Info/Brick Info/Brick Info.rbf",
    ]:
        if rbf_path.exists():
            data = bytearray(rbf_path.read_bytes())
            idx = data.find(bytes([0x81, 0x0A, 0x07, 0x57]))
            if idx != -1:
                data[idx + 2] = 0x10  # LC0(16) fits comfortably in DATAS Text 24
                rbf_path.write_bytes(bytes(data))
                print(f"Patched {rbf_path} at 0x{idx+2:x}: 0x07 -> 0x10")
            elif data.find(bytes([0x81, 0x0A, 0x10, 0x57])) != -1:
                print(f"Already patched: {rbf_path}")
            else:
                raise RuntimeError(f"Could not find UI_READ(GET_FW_VERS, 7) in {rbf_path}")


if __name__ == "__main__":
    main()
