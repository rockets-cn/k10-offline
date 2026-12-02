#!/usr/bin/env python3
"""Generate main/k10_font.h: 24x24 CJK glyphs + 12x24 ASCII glyphs, 1bpp.

Character set = every character used by the offline FAQ answers (k10_faq.c)
plus the UI strings below plus printable ASCII. Anything outside the set draws
as a box, which is fine because ASR output is the only uncontrolled text.
"""
import re
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
FAQ = ROOT / "main" / "k10_faq.c"
OUT = ROOT / "main" / "k10_font.h"
TTF = "/System/Library/Fonts/Hiragino Sans GB.ttc"

# Every on-screen string the firmware can print. Keep in sync with k10_lcd_ui.
UI_TEXT = """
K10 参数问答 就绪 正在听 识别中 正在回答 出错 请再说一次
按住 A 键说话 松开后自动回答 问 答 识别合成 用时 秒
蓝牙 芯片 主频 内存 闪存 屏幕 摄像头 无线 传感器 麦克风 扬声器 彩灯 存储 供电 你好 谢谢
● ○ ■ □ ─ │ ┌ ┐ └ ┘ ／ ● • …
"""

CN_W, CN_H = 24, 24
AS_W, AS_H = 12, 24


def collect_chars():
    """Screen-visible strings only: skip printf/ESP_LOG lines, which never reach the panel."""
    sources = [FAQ, ROOT / "main" / "main.c", ROOT / "main" / "k10_lcd.c"]
    chars = set()
    for src in sources:
        for line in src.read_text(encoding="utf-8").splitlines():
            if "printf" in line or "ESP_LOG" in line or "snprintf" in line:
                continue
            for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', line):
                chars.update(ch for ch in lit if ord(ch) > 0x7E)
    chars.update(ch for ch in UI_TEXT if ch.strip())
    chars.discard("\\")
    return chars


def render(ch, font, box_w, box_h):
    canvas = Image.new("L", (box_w * 2, box_h * 2), 0)
    draw = ImageDraw.Draw(canvas)
    draw.text((box_w // 2, box_h // 2), ch, fill=255, font=font, anchor="mm")
    bbox = canvas.getbbox()
    if bbox is None:
        return [[0] * box_w for _ in range(box_h)]
    glyph = canvas.crop(bbox)
    # centre the ink box; CJK is already square, ASCII sits on the baseline
    ox = (box_w - glyph.width) // 2
    oy = (box_h - glyph.height) // 2
    out = [[0] * box_w for _ in range(box_h)]
    for y in range(glyph.height):
        for x in range(glyph.width):
            px = glyph.getpixel((x, y))
            py, pxx = y + oy, x + ox
            if px >= 110 and 0 <= py < box_h and 0 <= pxx < box_w:
                out[py][pxx] = 1
    return out


def pack(bits, w, h):
    stride = (w + 7) // 8
    buf = bytearray(stride * h)
    for y in range(h):
        for x in range(w):
            if bits[y][x]:
                buf[y * stride + x // 8] |= 0x80 >> (x % 8)
    return bytes(buf)


def main():
    if not Path(TTF).exists():
        sys.exit("font file missing: " + TTF)
    chars = collect_chars()
    cjk = sorted(ch for ch in chars if ord(ch) > 0x7E)
    ascii_chars = [chr(c) for c in range(0x20, 0x7F)]

    f_cn = ImageFont.truetype(TTF, CN_H)
    f_as = ImageFont.truetype(TTF, AS_H - 2)

    cn_bits, cn_idx = [], []
    for ch in cjk:
        cn_bits.append(pack(render(ch, f_cn, CN_W, CN_H), CN_W, CN_H))
        cn_idx.append(ord(ch))
    as_bits = [pack(render(ch, f_as, AS_W, AS_H), AS_W, AS_H) for ch in ascii_chars]

    lines = [
        "/* 自动生成，勿手改。tools/gen_font.py",
        " * %d 个方块字 %dx%d + %d 个 ASCII %dx%d（1bpp，行优先，高位在左） */"
        % (len(cjk), CN_W, CN_H, len(ascii_chars), AS_W, AS_H),
    ]
    lines.append("")
    lines.append("static const int k10_font_cn_w = %d, k10_font_cn_h = %d;" % (CN_W, CN_H))
    lines.append("static const int k10_font_as_w = %d, k10_font_as_h = %d;" % (AS_W, AS_H))
    lines.append("")
    lines.append("/* 升序码点表，二分查找 */")
    lines.append("static const unsigned int k10_font_cn_cp[%d] = {" % len(cn_idx))
    for i in range(0, len(cn_idx), 10):
        lines.append("    " + ", ".join("0x%04X" % c for c in cn_idx[i:i + 10]) + ",")
    lines.append("};")
    lines.append("")
    lines.append("static const unsigned char k10_font_cn[%d][%d] = {" % (len(cn_idx), ((CN_W + 7) // 8) * CN_H))
    for cp, data in zip(cn_idx, cn_bits):
        lines.append("    {%s}, /* %s */" % (",".join("0x%02X" % b for b in data), chr(cp)))
    lines.append("};")
    lines.append("")
    lines.append("static const unsigned char k10_font_as[%d][%d] = {" % (len(ascii_chars), ((AS_W + 7) // 8) * AS_H))
    for ch, data in zip(ascii_chars, as_bits):
        lines.append("    {%s}, /* %s */" % (",".join("0x%02X" % b for b in data),
                                             "space" if ch == " " else ch))
    lines.append("};")
    lines.append("")
    OUT.write_text("\n".join(lines), encoding="utf-8")
    print("glyphs: cjk=%d ascii=%d  bytes=%d  -> %s"
          % (len(cjk), len(ascii_chars),
             len(cn_idx) * CN_W * CN_H // 8 + len(ascii_chars) * AS_W * AS_H // 8, OUT))
    print("covers:", "".join(chr(c) for c in cn_idx)[:200])


if __name__ == "__main__":
    main()
