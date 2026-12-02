#!/usr/bin/env python3
"""生成 LVGL 中文字库（main/fonts/*.c）。

字符集不手写：扫 main/*.c 里所有字符串字面量，取出实际会上屏的字符，
再加上 ASCII 可打印区与界面用到的符号，保证不会再出现"字库缺字变空白"。

字体源默认自动探测本机的中文字体（macOS 的 Hiragino / PingFang，Linux 的
Noto Sans CJK，Windows 的 msyh / simhei），也可以用 --font 或环境变量
K10_FONT 指定任意 .ttf/.otf/.ttc。.ttc 是字体集合，lv_font_conv 不认，
所以先用 fontTools 抽出第 0 个字面存成 ttf，缓存到 build/lvgl-fonts/。

依赖：node（npx）+ 一次 lv_font_conv（npx 会自动装，或预先
`npm i -g lv_font_conv`）；只有输入是 .ttc 时才需要 fontTools。

关键约束（踩过的坑）：必须 --no-compress。lv_font_conv 默认开 RLE，
RLE 字体在部分预编译/精简 LVGL 上不报错但一个字都不画。
"""
import argparse
import ast
import os
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT_DIR = ROOT / "main" / "fonts"
CACHE = ROOT / "build" / "lvgl-fonts"

# 自动探测顺序：先本机常见路径，再名字匹配。任选其一存在即可。
FONT_CANDIDATES = [
    # macOS
    "/System/Library/Fonts/Hiragino Sans GB.ttc",
    "/System/Library/Fonts/PingFang.ttc",
    "/System/Library/Fonts/STHeiti Light.ttc",
    # Linux
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
    "/usr/share/fonts/truetype/arphic/uming.ttc",
    # Windows
    "C:/Windows/Fonts/msyh.ttc",
    "C:/Windows/Fonts/simhei.ttf",
    "C:/Windows/Fonts/simsun.ttc",
]

# 界面用到但不来自源码字符串的符号：状态圆点、箭头、省略号、全角空格
EXTRA = "●○·…—–→←↑↓“”‘’《》【】、。，！？；：（）%％"

SIZES = [(24, "k10_font_24"), (16, "k10_font_16")]


def collect_chars():
    chars = set()
    for src in sorted((ROOT / "main").glob("*.c")):
        text = src.read_text(encoding="utf-8")
        for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', text):
            try:
                lit = ast.literal_eval('"' + lit + '"')
            except (SyntaxError, ValueError):
                continue
            for ch in lit:
                if ord(ch) >= 0x20:
                    chars.add(ch)
    for ch in EXTRA:
        chars.add(ch)
    for cp in range(0x20, 0x7F):
        chars.add(chr(cp))
    # Hangul/emoji 之类不排；只要 BMP 内的可见字符
    return "".join(sorted(chars, key=ord))


def find_font(explicit=None):
    """--font / K10_FONT / 自动探测，返回 Path。"""
    for cand in (explicit, os.environ.get("K10_FONT")):
        if cand:
            p = pathlib.Path(cand).expanduser()
            if not p.exists():
                sys.exit(f"指定的字体不存在：{p}")
            return p
    for cand in FONT_CANDIDATES:
        p = pathlib.Path(cand)
        if p.exists():
            return p
    sys.exit(
        "找不到中文字体。用 --font 指定一个含中文的 .ttf/.otf/.ttc，"
        "或设置环境变量 K10_FONT，例如：\n"
        "  python3 tools/gen_lvgl_fonts.py --font /path/to/NotoSansCJK-Regular.ttc"
    )


def ensure_ttf(font_path):
    """把字体转成 lv_font_conv 能吃的单字面 .ttf（ttc 取第 0 个）。"""
    if font_path.suffix.lower() in (".ttf", ".otf"):
        return font_path
    CACHE.mkdir(parents=True, exist_ok=True)
    ttf = CACHE / (font_path.stem.replace(" ", "") + ".ttf")
    if ttf.exists() and ttf.stat().st_size > 100000:
        return ttf
    try:
        from fontTools.ttLib import TTCollection
    except ImportError:
        sys.exit("输入是字体集合（.ttc），需要 fontTools：python3 -m pip install --user fonttools")
    TTCollection(str(font_path)).fonts[0].save(str(ttf))
    print(f"提取字体 {font_path} -> {ttf}")
    return ttf


def gen_font(ttf, symbols, size, name):
    out = OUT_DIR / f"{name}.c"
    cmd = [
        "npx", "--no-install", "lv_font_conv",
        "--font", str(ttf),
        "--symbols", symbols,
        "--size", str(size),
        "--bpp", "4",
        "--format", "lvgl",
        "--no-compress",
        "--no-kerning",
        "--lv-font-name", name,
        "-o", str(out),
    ]
    try:
        subprocess.run(cmd, check=True, cwd=str(ROOT))
    except FileNotFoundError:
        sys.exit("找不到 npx，请先安装 Node.js；或 npm i -g lv_font_conv")
    except subprocess.CalledProcessError:
        sys.exit(
            "lv_font_conv 调用失败。首次使用需要先装它：\n"
            "  npm i -g lv_font_conv    # 或 npx lv_font_conv（会临时下载）"
        )
    # lv_font_conv 1.5.3 无条件写 .user_data，而 LVGL 8.3.11 的 lv_font_t 里没有这个字段
    text = out.read_text(encoding="utf-8")
    text = re.sub(r"^\s*\.user_data\s*=\s*NULL,\s*$\n", "", text, flags=re.M)
    out.write_text(text, encoding="utf-8")
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="只统计字符集，不生成")
    ap.add_argument("--font", help="字体文件（.ttf/.otf/.ttc）；默认自动探测")
    args = ap.parse_args()

    symbols = collect_chars()
    cjk = sum(1 for c in symbols if ord(c) > 0x7F)
    print(f"字符集 {len(symbols)} 个（CJK/全角 {cjk}，ASCII {len(symbols) - cjk}）")
    if args.check:
        print(symbols)
        return

    if shutil.which("npx") is None:
        sys.exit("找不到 npx，请先安装 Node.js（lv_font_conv 是 node 工具）")

    font_path = find_font(args.font)
    print(f"字体源：{font_path}")
    ttf = ensure_ttf(font_path)
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for size, name in SIZES:
        out = gen_font(ttf, symbols, size, name)
        print(f"{name}: {size}px 4bpp -> {out.relative_to(ROOT)} {out.stat().st_size // 1024}KB")


if __name__ == "__main__":
    main()
