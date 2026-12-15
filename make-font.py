#!/usr/bin/env python3
"""Встроенный растровый шрифт для BootMenu: Latin + Cyrillic + Chinese (SC).

Использует Noto Sans (Material Design) для латиницы/кириллицы и Noto Sans CJK SC
для всех китайских иероглифов, встречающихся в Lang.c и других исходниках меню.
"""
import os, re
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
MENU_DIR = os.path.join(HERE, "edk2-msm/Platform/RenegadePkg/Applications/BootMenu")
TTF_SMALL = "/usr/share/fonts/noto/NotoSans-Medium.ttf"
TTF_BIG   = "/usr/share/fonts/noto/NotoSans-Bold.ttf"
TTF_CJK   = "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc"
SIZES = [("SMALL", 22, TTF_SMALL), ("BIG", 36, TTF_BIG)]

def find_cjk_sc_index():
    for idx in range(10):
        try:
            f = ImageFont.truetype(TTF_CJK, 24, index=idx)
            name = " ".join(f.getname())
            if "SC" in name and "Mono" not in name:
                return idx
        except Exception:
            break
    return 0

def scan_source_chars():
    extra = set()
    for fn in ("Lang.c", "BootMenu.c", "Extras.c", "Games.c", "AndroidBoot.c", "Touch.c"):
        p = os.path.join(MENU_DIR, fn)
        if not os.path.exists(p):
            continue
        txt = open(p, "r", encoding="utf-8").read()
        for m in re.finditer(r'L"([^"]*)"', txt):
            for ch in m.group(1):
                if ord(ch) >= 0x20 and ord(ch) <= 0xFFFF:
                    extra.add(ch)
    return extra

def charset():
    cs = [chr(c) for c in range(0x20, 0x7F)]                 # ASCII
    cs += [chr(0x401), chr(0x451)]                            # Ё ё
    cs += [chr(c) for c in range(0x410, 0x450)]               # А..я
    cs += ["—", "…", "«", "»", "·", "•", "°", "→", "、", "，", "。"]
    cs += list(scan_source_chars())
    return sorted(set(cs), key=ord)

def render(size_px, ttf_main, cjk_idx):
    font_main = ImageFont.truetype(ttf_main, size_px)
    font_cjk  = ImageFont.truetype(TTF_CJK, size_px, index=cjk_idx)
    asc_m, desc_m = font_main.getmetrics()
    asc_c, desc_c = font_cjk.getmetrics()
    asc = max(asc_m, asc_c)
    desc = max(desc_m, desc_c)
    h = asc + desc
    glyphs = []
    data = bytearray()
    for ch in charset():
        is_cjk = ord(ch) >= 0x2E80
        f = font_cjk if is_cjk else font_main
        f_asc, _ = f.getmetrics()
        y_off = asc - f_asc
        adv = int(round(f.getlength(ch)))
        w = max(adv, 1)
        img = Image.new("L", (w + 4, h + 4), 0)
        d = ImageDraw.Draw(img)
        d.text((0, y_off), ch, font=f, fill=255)
        px = img.crop((0, 0, w, h)).tobytes()
        glyphs.append((ord(ch), len(data), w, adv))
        data += px
    return h, glyphs, bytes(data)

def emit():
    cjk_idx = find_cjk_sc_index()
    print(f"Using small={TTF_SMALL}, big={TTF_BIG}, cjk={TTF_CJK}[{cjk_idx}]")
    out_h = [
        "/** @file",
        "  Встроенный растровый шрифт: латиница, кириллица и 简体中文.",
        "  Создаётся make-font.py из Noto Sans + Noto Sans CJK SC.",
        "**/", "#ifndef FONT_H_", "#define FONT_H_", "",
        "#include \"BootMenu.h\"", "",
        "typedef struct {", "  UINT16 Code;", "  UINT32 Offset;",
        "  UINT8  Width;", "  UINT8  Advance;", "} GLYPH;", "",
        "typedef struct {", "  UINT8        Height;", "  UINTN        Count;",
        "  CONST GLYPH *Glyphs;", "  CONST UINT8 *Bits;", "} FONT;", "",
        "extern CONST FONT gFontSmall;", "extern CONST FONT gFontBig;", "",
        "#endif"
    ]
    open(os.path.join(MENU_DIR, "Font.h"), "w").write("\n".join(out_h) + "\n")

    body = [
        "/** @file",
        "  Встроенный растровый шрифт. Создан make-font.py, руками не правится.",
        "**/", "#include \"Font.h\"", ""
    ]
    total = 0
    for name, px, ttf in SIZES:
        h, glyphs, data = render(px, ttf, cjk_idx)
        total += len(data)
        body.append(f"STATIC CONST GLYPH mGlyphs{name}[] = {{")
        for code, off, w, adv in glyphs:
            body.append(f"  {{ 0x{code:04X}, {off}, {w}, {adv} }},")
        body.append("};")
        body.append(f"STATIC CONST UINT8 mBits{name}[] = {{")
        line = []
        for b in data:
            line.append(str(b))
            if len(line) == 32:
                body.append("  " + ",".join(line) + ",")
                line = []
        if line:
            body.append("  " + ",".join(line) + ",")
        body.append("};")
        body.append(f"CONST FONT gFont{name.capitalize()} = {{ {h}, "
                    f"{len(glyphs)}, mGlyphs{name}, mBits{name} }};")
        body.append("")
        print(f"  {name:6s} {px}px: высота {h}, знаков {len(glyphs)}, растр {len(data)//1024} КиБ")
    open(os.path.join(MENU_DIR, "Font.c"), "w").write("\n".join(body) + "\n")
    print(f"  всего растра: {total//1024} КиБ")

emit()
