# -*- coding: utf-8 -*-
"""生成取件码 UI 的原生 16px 点阵字库，并派生出 32px 大字。

字体：ZhengGeDianHei-16（正格点黑 16，SIL OFL 1.1）
- 16px：正文、标题、日期、驿站、状态
- 32px：取件码大字，由 16px 字形整数 2 倍放大，保持像素对齐

用法：
    python tools/gen_fonts.py

墨水屏只能显示这里包含的字符。新增固定提示文字时，把新字符补进 TEXTS，
再运行本脚本；网页端不受此限制。
"""

import os
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
FONT_PATH = Path(os.environ.get(
    "PIXEL_FONT", str(ROOT / "tools" / "fonts" / "ZhengGeDianHei-16.ttf")))
OUT = ROOT / "main" / "fonts.c"

# 固定 UI 文案 + 常见驿站名 + ASCII（取件码/时间/IP）
TEXTS = [
    "取件码暂无共条待取最新驿站手机后四位到达时间月日周星期一二三四五六日今天",
    "未连接已连接离线正在同步网络地址管理页面添加删除清空已取提交请输入例如柜机",
    "来源手动推送备注更多未显示打开浏览器访问等待刷新成功失败错误已存在列表满未找到操作",
    "尾号还有请网页查看填写未知菜鸟妈妈邻里兔喜熊猫快收丰巢速递易邮政便民服务站京东",
    "快递柜门卫超市水果店刚先喵生活便利店",
    "0123456789",
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ",
    "abcdefghijklmnopqrstuvwxyz",
    "-_./: ",
]
CHARS = sorted(set("".join(TEXTS)))
_FONT_CACHE = {}


def get_font(path, size):
    key = (str(path), size)
    if key not in _FONT_CACHE:
        _FONT_CACHE[key] = ImageFont.truetype(str(path), size)
    return _FONT_CACHE[key]



def c_string(ch):
    if ch == " ":
        return '" "'
    b = ch.encode("utf-8")
    if len(b) == 1 and 32 <= b[0] < 127 and ch not in ('"', "\\"):
        return '"' + ch + '"'
    return '"' + "".join("\\x%02X" % x for x in b) + '"'


def make_glyph(ch, size, font_path):
    font = get_font(font_path, size)
    ascent, descent = font.getmetrics()
    canvas_w, canvas_h = size * 2 + 16, size * 2 + 16
    img = Image.new("L", (canvas_w, canvas_h), 0)
    draw = ImageDraw.Draw(img)
    draw.text((8, 8 + ascent), ch, font=font, fill=255, anchor="ls")
    bbox = img.getbbox()

    advance = max(0, round(font.getlength(ch)))
    if bbox is None:
        return {
            "w": 0, "h": 0, "xoff": 0, "yoff": 0,
            "adv": advance, "bytes": b"",
        }, ascent + descent

    glyph = img.crop(bbox)
    w, h = glyph.size
    bpr = (w + 7) // 8
    data = bytearray(bpr * h)
    px = glyph.load()
    for y in range(h):
        for x in range(w):
            if px[x, y] > 127:
                data[y * bpr + x // 8] |= 0x80 >> (x & 7)

    return {
        "w": w, "h": h,
        "xoff": bbox[0] - 8,
        "yoff": bbox[1] - 8,
        "adv": advance,
        "bytes": bytes(data),
    }, ascent + descent


def scale_glyph(glyph, factor):
    """整数倍放大 1bpp 字形，用于从 16px 得到锐利的 32px 大字。"""
    if not glyph["bytes"] or factor <= 1:
        return glyph
    sw, sh = glyph["w"], glyph["h"]
    dw, dh = sw * factor, sh * factor
    sbpr = (sw + 7) // 8
    dbpr = (dw + 7) // 8
    data = bytearray(dbpr * dh)
    src = glyph["bytes"]
    for sy in range(sh):
        for sx in range(sw):
            if src[sy * sbpr + (sx >> 3)] & (0x80 >> (sx & 7)):
                for dy in range(factor):
                    for dx in range(factor):
                        x = sx * factor + dx
                        y = sy * factor + dy
                        data[y * dbpr + (x >> 3)] |= 0x80 >> (x & 7)
    return {
        "w": dw, "h": dh,
        "xoff": glyph["xoff"] * factor,
        "yoff": glyph["yoff"] * factor,
        "adv": glyph["adv"] * factor,
        "bytes": bytes(data),
    }


def main():
    if not FONT_PATH.exists():
        sys.exit("找不到字体文件: %s" % FONT_PATH)

    lines = []
    lines.append("// 自动生成：ZhengGeDianHei-16 16px 原生点阵 + 2x 32px 大字")
    lines.append("// 字体许可：SIL Open Font License 1.1；字库只包含 UI 用到的子集")
    lines.append('#include "fonts.h"')
    lines.append("")

    for prefix, factor in (("g16", 1), ("g32", 2)):
        entries = []
        line_height = 0
        for i, ch in enumerate(CHARS):
            base, lh = make_glyph(ch, 16, FONT_PATH)
            glyph = scale_glyph(base, factor)
            line_height = max(line_height, lh * factor)
            name = "%s_%d" % (prefix, i)
            if glyph["bytes"]:
                lines.append("static const uint8_t %s[] = {" % name)
                vals = ["0x%02X" % b for b in glyph["bytes"]]
                for j in range(0, len(vals), 16):
                    lines.append("    " + ", ".join(vals[j:j + 16]) + ",")
                lines.append("};")
                ptr = name
            else:
                ptr = "NULL"
            entries.append((ch, glyph, ptr))
        lines.append("")

        lines.append("static const gfx_glyph_t %s_glyphs[] = {" % prefix)
        for ch, glyph, ptr in entries:
            lines.append(
                "    {%s, %d, %d, %d, %d, %d, %s},"
                % (c_string(ch), glyph["w"], glyph["h"], glyph["xoff"],
                   glyph["yoff"], glyph["adv"], ptr)
            )
        lines.append("};")
        lines.append("")
        size = 16 * factor
        lines.append(
            "const gfx_font_t gfx_font%d = {%d, %s_glyphs, "
            "sizeof(%s_glyphs) / sizeof(%s_glyphs[0])};"
            % (size, line_height, prefix, prefix, prefix)
        )
        lines.append("")

    OUT.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print("chars:", len(CHARS))
    print("output:", OUT)
    print("size:", OUT.stat().st_size)


if __name__ == "__main__":
    main()
