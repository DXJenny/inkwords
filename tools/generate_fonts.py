#!/usr/bin/env python3
"""
tools/generate_fonts.py
Generates C++ bitmap font data (Font16, Font20, Font24, Font32, Font48, Font64) for the E-Paper display.
Supports ASCII, IPA phonetic symbols, and Chinese characters.
"""

import os
import sys
import json
import math
from PIL import Image, ImageFont, ImageDraw

PROJECT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEADER_PATH = os.path.join(PROJECT_DIR, "include", "font_data.h")
CPP_PATH = os.path.join(PROJECT_DIR, "src", "ui", "font_data.cpp")

# 开源字体, 不随仓库提交, 下载地址与许可见 tools/fonts/README.md
FONT_DIR = os.path.join(PROJECT_DIR, "tools", "fonts")
ZH_FONT_PATH = os.path.join(FONT_DIR, "NotoSansCJKsc-Medium.otf")
EN_FONT_PATH = os.path.join(FONT_DIR, "DejaVuSansCondensed.ttf")
# 书页风界面: 衬线中文 + 衬线英文 (都是 SIL OFL 1.1)
ZH_SERIF_PATH = os.path.join(FONT_DIR, "NotoSerifCJKsc-SemiBold.otf")
LORA_PATH = os.path.join(FONT_DIR, "Lora[wght].ttf")
LORA_ITALIC_PATH = os.path.join(FONT_DIR, "Lora-Italic[wght].ttf")

def deck_paths():
    # 自己的词库 (sdcard_dist, 不提交) + 仓库自带的示例词库 (sample_sdcard)
    import glob
    paths = []
    for root in ("sdcard_dist", "sample_sdcard"):
        decks_dir = os.path.join(PROJECT_DIR, root, "spell", "decks")
        paths += [p for p in sorted(glob.glob(os.path.join(decks_dir, "*.json")))
                  if os.path.basename(p) != "manifest.json"]
    if not paths:
        sys.exit("No decks found in sdcard_dist/ or sample_sdcard/")
    return paths


def collect_deck_field(field):
    chars = set()
    for deck_path in deck_paths():
        with open(deck_path, "r", encoding="utf-8") as f:
            for card in json.load(f).get("cards", []):
                chars.update(card.get(field, ""))
    return chars


def gb2312_hanzi():
    """GB2312 一、二级汉字, 共 6763 个: 换任意中文释义词库都不用重新生成字库"""
    chars = []
    for hi in range(0xB0, 0xF8):
        for lo in range(0xA1, 0xFF):
            try:
                chars.append(bytes([hi, lo]).decode("gb2312"))
            except UnicodeDecodeError:
                pass  # D7FA..D7FE 为空位
    return chars

def gb2312_symbols():
    """GB2312 第 1~3 区: 中文标点、常用符号、全角 ASCII"""
    chars = []
    for hi in range(0xA1, 0xA4):
        for lo in range(0xA1, 0xFF):
            try:
                chars.append(bytes([hi, lo]).decode("gb2312"))
            except UnicodeDecodeError:
                pass
    return chars

def latin_extra():
    """带重音的拉丁字母 (café, naïve, Æ ...): Latin-1 补充 + 拉丁扩展 A"""
    return [chr(c) for c in range(0xA0, 0x180)]

def ipa_chars():
    """IPA 音标与修饰符号"""
    return [chr(c) for c in range(0x250, 0x300)]

def collect_characters():
    chars = set(collect_ui_characters())

    # Collect all text from every deck (spbcn_r1/r2/r3, sample, ...)
    for k in ["en", "ipa", "zh", "ex", "cat", "def"]:
        chars.update(collect_deck_field(k))
    return sorted(chars)

def collect_ui_characters():
    """界面文案用到的字: 源码与头文件里的全部字符 + 下面列出的 UI 字符串"""
    chars = set()

    import glob

    # 1. Collect all text from source code & headers
    for path in glob.glob(os.path.join(PROJECT_DIR, "src", "**", "*.cpp"), recursive=True) + \
                glob.glob(os.path.join(PROJECT_DIR, "include", "**", "*.h"), recursive=True):
        if "font_data" in path:
            continue
        with open(path, "r", encoding="utf-8") as f:
            chars.update(f.read())

    # 2. Explicit UI strings & special symbols
    ui_text = (
        "SPBCN R1 单词速记 盒 Box 12345 卡片 第 张 "
        "按压中键 翻面 上拨: 记住了 (+1盒) 下拨: 没记住 (回盒1) "
        "BOOT键: 发音 播放发音 已揭晓答案 今日完成 易错点 分类 "
        "释义 英文释义 例句 长按BOOT键 全刷清残影 恭喜！所有卡片已掌握！ "
        "当前进度 词库 双击菜单 ▲▼●■□ / "
        "【中文释义】【英文定义】【例句】发音 上一张 下一张 长按 BOOT 键可消除墨水屏残影 "
        "【 Leitner 5 盒分布统计 】 重新开始复习 (已完全掌握 ★) 恭喜！ 今日卡片复习完成 "
        "◆ 中文释义 ◆ 英文释义 ◆ 典型例句 "
        "▲ 上拨 · 没记住  (重置盒1) "
        "▼ 下拨 · 记住了  (+1盒晋级) "
        "● 按中键 · 看释义 ● 按中键 · 开始新一轮复习 "
        "BOOT 发音 ★ Leitner 盒 "
        "◆ Leitner 5 盒进阶分布 ◆ ★ 掌握 "
        "Leitner 间隔复习 · 明日继续保持 "
        "共 10 张卡片已完成 Leitner 评定 --% "
        "\u2026 "  # 折行截断省略号 (源码中以 UTF-8 转义写出, 扫描不到)
    )
    chars.update(ui_text)

    # Extract unique characters (code >= 32)
    valid_chars = sorted(list(set([c for c in chars if ord(c) >= 32])))
    return valid_chars

SUPERSAMPLE = 4

def render_supersampled(ch, font, width, height):
    """英文按 4 倍尺寸灰度渲染再缩小、取 50% 阈值。单色渲染会逐字微调, n/x 比 h/l 低 1px,
    一行字高低起伏; 这里把基线固定在整像素 (ascent) 上, 所有字母同一基线。"""
    k = SUPERSAMPLE
    big = ImageFont.truetype(font.path, font.size * k)
    ascent = font.getmetrics()[0]
    img = Image.new("L", (width * k, height * k), 0)
    ImageDraw.Draw(img).text((0, ascent * k), ch, font=big, fill=255, anchor="ls")
    img = img.resize((width, height), Image.BOX)
    return img.point(lambda v: 1 if v >= 128 else 0, mode="1")

def widen_thin_stems(img):
    """16/20px 英文渲染后竖笔有 1px 也有 2px, 墨水屏上看着粗细不一。
    把每行里 1px 宽的笔画向右补 1px (右侧留得出 1px 空隙时才补, 免得糊住字怀), 统一成 2px。"""
    w, h = img.size
    src = img.load()
    out = img.copy()
    dst = out.load()
    for y in range(h):
        for x in range(w):
            if (src[x, y] and (x == 0 or not src[x - 1, y]) and x + 1 < w and not src[x + 1, y]
                    and (x + 2 >= w or not src[x + 2, y])):
                dst[x + 1, y] = 1
    return out

def pick_font(ch, zh_font, en_font):
    # 中文、全角标点与特殊符号用中文字体; 间隔号 · (U+00B7) 走英文字体, 保持窄字符
    return zh_font if (ord(ch) >= 0x2000 or ch in "▲▼●■□◆★☆") else en_font

_NOTDEF = {}

def has_glyph(ch, zh_font, en_font):
    """字体里没有的字会画成同一个 .notdef 方框; 与一个必定缺失的码位比对"""
    font = pick_font(ch, zh_font, en_font)
    if ch == " " or ord(ch) < 0x80:
        return True
    key = id(font)
    if key not in _NOTDEF:
        _NOTDEF[key] = bytes(font.getmask("\U0010FFFD"))
    return bytes(font.getmask(ch)) != _NOTDEF[key]

def render_glyph(ch, font_size, zh_font, en_font):
    code = ord(ch)
    # emoji 两套字体都没有, 不要放进 UI 文案
    font = pick_font(ch, zh_font, en_font)

    # Calculate dimensions
    # For space
    if ch == ' ':
        width = font_size // 3
        height = font_size
        return {
            "unicode": code,
            "width": width,
            "height": height,
            "advance": width,
            "bitmap": [0] * (((width + 7) // 8) * height)
        }

    bbox = font.getbbox(ch)
    if not bbox:
        return None

    # 中文字体的 ascent 比英文字体大, 原样画会整体偏下; 上移到与英文同一基线 (但不裁掉字顶)
    dy = 0
    if font is zh_font:
        dy = max(en_font.getmetrics()[0] - zh_font.getmetrics()[0], -bbox[1])
        bbox = (bbox[0], bbox[1] + dy, bbox[2], bbox[3] + dy)

    # bbox: (x0, y0, x1, y1)
    bw = bbox[2] - bbox[0]
    bh = bbox[3] - bbox[1]
    adv = int(round(font.getlength(ch)))

    # Height is at least font_size; extend it to fit descenders (g/j/p/q/y reach
    # below font_size). The top stays at y=0, so layout coordinates are unaffected.
    width = max(adv, bw + max(0, bbox[0]))
    if width <= 0:
        width = font_size // 2
    height = max(font_size, bbox[3])

    # Create image and draw
    if font is en_font:
        img = render_supersampled(ch, font, width, height)
    else:
        img = Image.new("1", (width, height), 0)
        draw = ImageDraw.Draw(img)
        draw.text((0, dy), ch, font=font, fill=1)

    if font is en_font and font_size in (16, 20):
        img = widen_thin_stems(img)

    # Convert to 1-bit packed bytes (row-major, MSB first)
    row_bytes = (width + 7) // 8
    bitmap = []
    for y in range(height):
        for b in range(row_bytes):
            byte_val = 0
            for bit in range(8):
                px = b * 8 + bit
                if px < width:
                    if img.getpixel((px, y)):
                        byte_val |= (1 << (7 - bit))
            bitmap.append(byte_val)

    return {
        "unicode": code,
        "width": width,
        "height": height,
        "advance": adv if adv > 0 else width,
        "bitmap": bitmap
    }

def load_font(path, size, weight=None):
    f = ImageFont.truetype(path, size)
    if weight:
        f.set_variation_by_axes([weight])
    return f

def render_serif_glyph(ch, size, zh_path, en_path, en_weight):
    """衬线字库: 中英文都按 4 倍灰度渲染再缩小 (笔画粗细均匀), 统一放在英文字体的基线上"""
    en = load_font(en_path, size, en_weight)
    use_zh = zh_path and (ord(ch) >= 0x2000 or ch in "▲▼●■□◆★☆")
    if ch == " ":
        w = max(1, int(round(en.getlength(" "))))
        return {"unicode": ord(ch), "width": w, "height": size, "advance": w, "bitmap": [0] * (((w + 7) // 8) * size)}
    k = SUPERSAMPLE
    font = load_font(zh_path, size, None) if use_zh else en
    big = load_font(zh_path, size * k, None) if use_zh else load_font(en_path, size * k, en_weight)
    ascent = en.getmetrics()[0]
    if use_zh:
        # 中文字身居中对齐到英文大写字母高度附近: 字顶不超出 y=0
        zb = font.getbbox(ch, anchor="ls")
        if not zb:
            return None
        base = max(ascent, -zb[1])
    else:
        base = ascent
    bb = font.getbbox(ch, anchor="ls")
    if not bb or bb[2] <= bb[0]:
        return None
    adv = int(round(font.getlength(ch)))
    width = max(adv, bb[2] + 1) if bb[0] >= 0 else max(adv, bb[2] - bb[0] + 1)
    xoff = 0 if bb[0] >= 0 else -bb[0]
    height = max(size, base + bb[3] + 1)
    if width > 255 or height > 255 or adv > 127:
        raise SystemExit(f"glyph {ch!r} too big for GlyphInfo ({width}x{height}, adv {adv})")
    img = Image.new("L", (width * k, height * k), 0)
    ImageDraw.Draw(img).text((xoff * k, base * k), ch, font=big, fill=255, anchor="ls")
    img = img.resize((width, height), Image.BOX).point(lambda v: 1 if v >= 128 else 0, mode="1")
    row_bytes = (width + 7) // 8
    bitmap = []
    px = img.load()
    for y in range(height):
        for b in range(row_bytes):
            v = 0
            for bit in range(8):
                x = b * 8 + bit
                if x < width and px[x, y]:
                    v |= 1 << (7 - bit)
            bitmap.append(v)
    return {"unicode": ord(ch), "width": width, "height": height, "advance": adv if adv > 0 else width, "bitmap": bitmap}

def generate_serif_font(font_name, size, char_list, zh_path, en_path, en_weight):
    print(f"Generating {font_name} (size {size}px, serif)...")
    for path in (zh_path, en_path):
        if path and not os.path.exists(path):
            sys.exit(f"Missing font {path}; see tools/fonts/README.md")
    probe_zh = load_font(zh_path, size) if zh_path else None
    probe_en = load_font(en_path, size, en_weight)
    glyphs, skipped = [], []
    for ch in char_list:
        use_zh = probe_zh is not None and (ord(ch) >= 0x2000 or ch in "▲▼●■□◆★☆")
        if probe_zh is not None and not use_zh and ord(ch) >= 0x2000:
            continue
        if not has_glyph(ch, probe_zh or probe_en, probe_en) and ch != " ":
            skipped.append(ch)
            continue
        g = render_serif_glyph(ch, size, zh_path if use_zh else None, en_path, en_weight)
        if g:
            glyphs.append(g)
    if skipped:
        print(f"  {font_name}: {len(skipped)} chars not in the fonts, skipped: {''.join(skipped[:40])}")
    glyphs.sort(key=lambda x: x["unicode"])
    print(f"  {font_name}: {len(glyphs)} glyphs generated.")
    return glyphs

def generate_font(font_name, font_size, char_list):
    print(f"Generating {font_name} (size {font_size}px)...")
    for path in (ZH_FONT_PATH, EN_FONT_PATH):
        if not os.path.exists(path):
            sys.exit(f"Missing font {path}; see tools/fonts/README.md")
    zh_font = ImageFont.truetype(ZH_FONT_PATH, font_size)
    en_font = ImageFont.truetype(EN_FONT_PATH, font_size)

    glyphs = []
    skipped = []
    for ch in char_list:
        if not has_glyph(ch, zh_font, en_font):
            skipped.append(ch)
            continue
        g = render_glyph(ch, font_size, zh_font, en_font)
        if g:
            glyphs.append(g)
    if skipped:
        print(f"  {font_name}: {len(skipped)} chars not in the fonts, skipped: {''.join(skipped[:40])}")

    # Sort glyphs by unicode
    glyphs.sort(key=lambda x: x["unicode"])

    print(f"  {font_name}: {len(glyphs)} glyphs generated.")
    return glyphs

def main():
    print("Collecting characters from datasets and UI...")
    all_chars = collect_characters()
    print(f"Total unique characters to support: {len(all_chars)}")

    # ASCII subset (32..126)
    ascii_chars = [chr(c) for c in range(32, 127)]

    # 内置字符集, 与具体词库无关: 常用汉字 + 中文符号 + 带重音拉丁字母 + 音标
    builtin = gb2312_hanzi() + gb2312_symbols() + latin_extra() + ipa_chars()

    # Font 16/24: 全部 (内置 + 词库 + UI + 源码)
    chars_16 = sorted(set(all_chars + builtin))
    chars_24 = chars_16

    # Font 48: 中→英正面的大字中文释义 + 标题
    chars_48 = sorted(set(ascii_chars + gb2312_hanzi() + gb2312_symbols() + latin_extra() +
                          list("恭喜！今日复习完成设置已关机未检测到卡词库读取失败") +
                          [c for c in collect_deck_field("zh") if ord(c) >= 32]))

    f16_glyphs = generate_font("Font16", 16, chars_16)
    f24_glyphs = generate_font("Font24", 24, chars_24)
    f48_glyphs = generate_serif_font("Font48", 48, chars_48, ZH_SERIF_PATH, LORA_PATH, 600)
    # Font 64: 英→中正面的大字单词 (ASCII + 带重音拉丁字母)
    f64_glyphs = generate_font("Font64", 64, sorted(set(ascii_chars + latin_extra())))
    # Font 32: 英→中正面的音标
    chars_32 = sorted(set(ascii_chars + latin_extra() + ipa_chars() +
                          [c for c in collect_deck_field("ipa") if ord(c) >= 32]))
    f32_glyphs = generate_font("Font32", 32, chars_32)
    # Font 20: ASCII + UI 文案 (中文小字从 16px 放大到 20px, 笔画更均匀)
    # 也放进全部常用汉字: 候选词提示、提示页里会出现词典里的任意字
    chars_20 = sorted(set(ascii_chars + collect_ui_characters() + gb2312_hanzi() + gb2312_symbols()))
    f20_glyphs = generate_font("Font20", 20, chars_20)

    # 书页风: 衬线中文 (GB2312 全部汉字, 释义可能是任意字) + Lora 英文
    zh_full = sorted(set(ascii_chars + gb2312_hanzi() + gb2312_symbols() + latin_extra() + collect_ui_characters()))
    serif_extra = []
    serif_extra.append(("SerifZh32", generate_serif_font("SerifZh32", 32, zh_full, ZH_SERIF_PATH, LORA_PATH, 600)))
    serif_extra.append(("SerifZh24", generate_serif_font("SerifZh24", 24, zh_full, ZH_SERIF_PATH, LORA_PATH, 500)))
    latin = sorted(set(ascii_chars + latin_extra() + list("\u201c\u201d\u2018\u2019\u2026\u2013\u2014")))
    for name, size, path, weight in (("Lora80", 80, LORA_PATH, 600), ("Lora56", 56, LORA_PATH, 600),
                                     ("Lora34", 34, LORA_PATH, 600), ("Lora22", 22, LORA_PATH, 400),
                                     ("Lora22i", 22, LORA_ITALIC_PATH, 400), ("Lora18", 18, LORA_PATH, 400),
                                     ("Lora18i", 18, LORA_ITALIC_PATH, 500), ("Lora14", 14, LORA_PATH, 600)):
        serif_extra.append((name, generate_serif_font(name, size, latin, None, path, weight)))
    serif_extra.append(("Num120", generate_serif_font("Num120", 120, list("0123456789% "), None, LORA_PATH, 700)))

    # Write Header
    print(f"Writing {HEADER_PATH}...")
    with open(HEADER_PATH, "w", encoding="utf-8") as f:
        f.write("""#ifndef FONT_DATA_H
#define FONT_DATA_H

#include <stdint.h>
#include <stddef.h>

/**
 * @file font_data.h
 * @brief 墨水屏 1-bit 点阵字体定义 (Font16, Font20, Font24, Font32, Font48, Font64)
 *        内置 GB2312 全部 6763 个汉字、中文标点、带重音拉丁字母与 IPA 音标, 外加词库与 UI 用到的字
 */

struct GlyphInfo {
    uint32_t unicode;        // Unicode 字符码
    uint8_t  width;          // 点阵宽度
    uint8_t  height;         // 点阵高度
    int8_t   advance;        // 水平步进
    const uint8_t* bitmap;   // 1-bit 点阵数据 ((width + 7) / 8 * height 字节)
};

struct FontDef {
    uint8_t          height;
    uint16_t         glyph_count;
    const GlyphInfo* glyphs; // 按 unicode 升序排列，支持 O(log N) 二分查找
};

extern const FontDef Font16;
extern const FontDef Font24;
extern const FontDef Font48;
extern const FontDef Font64;  // 拉丁字母 (含重音), 无汉字
extern const FontDef Font32;  // 拉丁字母 + 音标, 无汉字
extern const FontDef Font20;  // 仅 ASCII + UI 文案
// 书页风界面 (衬线)
extern const FontDef SerifZh32;  // 思源宋体 SemiBold 32px, GB2312 全部汉字 + Lora 英文
extern const FontDef SerifZh24;  // 思源宋体 SemiBold 24px, 同上
extern const FontDef Lora80;     // 正面大字单词
extern const FontDef Lora56;     // 背面/查词结果的单词
extern const FontDef Lora34;     // 列表里的单词
extern const FontDef Lora22;     // 英文释义
extern const FontDef Lora22i;    // 例句 (斜体)
extern const FontDef Lora18;     // 页码、电量
extern const FontDef Lora18i;    // 词性、署名 (斜体)
extern const FontDef Lora14;     // MEANING / EXAMPLE 小标题
extern const FontDef Num120;     // 大数字 (天数、音量)

// 高效二分查找字符点阵
const GlyphInfo* font_find_glyph(const FontDef& font, uint32_t unicode);

#endif // FONT_DATA_H
""")

    # Write CPP
    print(f"Writing {CPP_PATH}...")
    with open(CPP_PATH, "w", encoding="utf-8") as f:
        f.write("""#include "font_data.h"
#include <stddef.h>

// ============================================================================
// 点阵数据数组
// ============================================================================
""")

        # Helper to dump bitmaps
        def dump_bitmaps(font_tag, glyphs):
            for i, g in enumerate(glyphs):
                hex_bytes = ", ".join([f"0x{b:02X}" for b in g["bitmap"]])
                f.write(f"static const uint8_t {font_tag}_bm_{i}[] = {{{hex_bytes}}};\n")

            f.write(f"\nstatic const GlyphInfo {font_tag}_glyphs[{len(glyphs)}] = {{\n")
            for i, g in enumerate(glyphs):
                f.write(f"    {{0x{g['unicode']:X}, {g['width']}, {g['height']}, {g['advance']}, {font_tag}_bm_{i}}},\n")
            f.write("};\n\n")

        dump_bitmaps("f16", f16_glyphs)
        dump_bitmaps("f24", f24_glyphs)
        dump_bitmaps("f48", f48_glyphs)
        dump_bitmaps("f64", f64_glyphs)
        dump_bitmaps("f32", f32_glyphs)
        dump_bitmaps("f20", f20_glyphs)
        for name, gl in serif_extra:
            dump_bitmaps(name.lower(), gl)

        f.write(f"const FontDef Font16 = {{ 16, {len(f16_glyphs)}, f16_glyphs }};\n")
        f.write(f"const FontDef Font24 = {{ 24, {len(f24_glyphs)}, f24_glyphs }};\n")
        f.write(f"const FontDef Font48 = {{ 48, {len(f48_glyphs)}, f48_glyphs }};\n")
        f.write(f"const FontDef Font32 = {{ 32, {len(f32_glyphs)}, f32_glyphs }};\n")
        f.write(f"const FontDef Font64 = {{ 64, {len(f64_glyphs)}, f64_glyphs }};\n")
        f.write(f"const FontDef Font20 = {{ 20, {len(f20_glyphs)}, f20_glyphs }};\n")
        for name, gl in serif_extra:
            size = int("".join(c for c in name if c.isdigit()))
            f.write(f"const FontDef {name} = {{ {size}, {len(gl)}, {name.lower()}_glyphs }};\n")
        f.write("\n")

        f.write("""const GlyphInfo* font_find_glyph(const FontDef& font, uint32_t unicode) {
    if (font.glyphs == nullptr || font.glyph_count == 0) return nullptr;

    int low = 0;
    int high = font.glyph_count - 1;
    while (low <= high) {
        int mid = low + (high - low) / 2;
        if (font.glyphs[mid].unicode == unicode) {
            return &font.glyphs[mid];
        } else if (font.glyphs[mid].unicode < unicode) {
            low = mid + 1;
        } else {
            high = mid - 1;
        }
    }
    return nullptr;
}
""")

    print("Font generation completed successfully!")

if __name__ == "__main__":
    main()
