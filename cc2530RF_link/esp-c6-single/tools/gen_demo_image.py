#!/usr/bin/env python3
# -*- coding: utf-8 -*-
r"""
gen_demo_image.py —— 生成 esp-c6-single 内嵌的 400x300 演示位图（15000 字节）→ main/image_data.c/.h

用法（在 esp-c6-single/ 目录下）:
    python tools\gen_demo_image.py

图像格式与 PC 端 pic_push_420.py 的 image_to_bits() 完全一致:
    400 x 300, 行优先, MSB first, bit=1 黑 (0=白), 共 15000 字节 = 157 块 x 96B (末块 24B)
即 blozi420 / LG213_only420 节点的 PL_IMG_BYTES(=15000) 统一图源。
"""
import os
import sys

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    sys.exit("需要 Pillow: pip install pillow")

IMG_W, IMG_H = 400, 300
IMG_BYTES = IMG_W * IMG_H // 8          # 15000

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN_DIR = os.path.abspath(os.path.join(HERE, "..", "main"))


def _font(names, size):
    """按候选顺序找一个可用字体"""
    for n in names:
        p = os.path.join(r"C:\Windows\Fonts", n)
        if os.path.exists(p):
            try:
                return ImageFont.truetype(p, size)
            except Exception:
                pass
    return ImageFont.load_default()


def _fit_font(draw, text, names, max_size, max_width=372):
    """从 max_size 开始自动缩字号，直到文字宽度 <= max_width（不裁边）"""
    for s in range(max_size, 7, -1):
        f = _font(names, s)
        bb = draw.textbbox((0, 0), text, font=f)
        if (bb[2] - bb[0]) <= max_width:
            return f
    return _font(names, 8)


def make_image():
    img = Image.new("L", (IMG_W, IMG_H), 255)     # 白底
    d = ImageDraw.Draw(img)

    # 外框 (3px 黑边)
    d.rectangle([0, 0, IMG_W - 1, IMG_H - 1], outline=0, width=3)

    cn_names = [u"msyhbd.ttc", u"simhei.ttf"]
    en_names = [u"arialbd.ttf", u"simhei.ttf"]
    mono_names = [u"consola.ttf", u"arial.ttf"]

    t_path = u"ESP32-C6  ->  CC2530  (single C6)"
    t_cn = u"ESP32-C6 单芯片推图"
    t_info = u"blozi 420  |  400 x 300  |  15000 B"
    t_foot = u"pic_link  C6->CC2530  demo image"

    f_en = _fit_font(d, t_path, en_names, 26, 372)
    f_cn = _fit_font(d, t_cn, cn_names, 58, 372)
    f_sm = _fit_font(d, t_info, mono_names, 22, 372)
    f_ft = _fit_font(d, t_foot, mono_names, 22, 372)

    def center(text, font, y, fill=0):
        bb = d.textbbox((0, 0), text, font=font)
        w = bb[2] - bb[0]
        d.text(((IMG_W - w) // 2 - bb[0], y), text, font=font, fill=fill)

    # ① 顶行: 链路标题
    center(t_path, f_en, 22)

    # ② 中文大标题
    center(t_cn, f_cn, 58)

    # ③ 分隔线
    d.line([20, 150, IMG_W - 20, 150], fill=0, width=2)

    # ④ 说明行
    center(t_info, f_sm, 164)

    # ⑤ 8x8 棋盘格条带（看分辨率/方向）
    y0 = 210
    for row in range(2):
        for col in range(25):
            if (row + col) & 1:
                x = 20 + col * 14
                d.rectangle([x, y0 + row * 14, x + 13, y0 + row * 14 + 13], fill=0)

    # ⑥ 底部小字
    center(t_foot, f_ft, 252)

    return img


def to_bits(img):
    """转 15000 字节位流: bit=1 黑, MSB first, 行优先 (与 pic_push_420.py 一致)"""
    mono = img.convert("1")            # 图本来就是纯黑白, 不需要再抖动
    px = list(mono.getdata())
    out = bytearray(IMG_BYTES)
    for i in range(IMG_BYTES):
        b = 0
        for bit in range(8):
            k = i * 8 + bit
            if k >= IMG_W * IMG_H:
                break
            if px[k] == 0:             # 黑 -> bit=1
                b |= 0x80 >> bit
        out[i] = b
    return bytes(out)


def main():
    img = make_image()
    bits = to_bits(img)

    # 预览图 (供肉眼确认, 不参与编译)
    preview = os.path.join(HERE, "demo_image_preview.png")
    img.save(preview)

    h_path = os.path.join(MAIN_DIR, "image_data.h")
    c_path = os.path.join(MAIN_DIR, "image_data.c")

    with open(h_path, "w", encoding="utf-8") as f:
        f.write("""/**
 * @file    image_data.h
 * @brief   内嵌 400x300 演示位图 (PL_DEMO_IMAGE[15000])
 *
 * 由 tools/gen_demo_image.py 自动生成，不要手改。
 * 格式: 400x300, 行优先, MSB first, bit=1 黑 (与 pic_push_420.py 的 image_to_bits 一致)
 */
#ifndef __IMAGE_DATA_H__
#define __IMAGE_DATA_H__

#include <stdint.h>

#define PL_DEMO_IMG_W    %d
#define PL_DEMO_IMG_H    %d
#define PL_DEMO_IMG_BYTES %d

extern const uint8_t PL_DEMO_IMAGE[PL_DEMO_IMG_BYTES];

#endif /* __IMAGE_DATA_H__ */
""" % (IMG_W, IMG_H, IMG_BYTES))

    with open(c_path, "w", encoding="utf-8") as f:
        f.write("""/**
 * @file    image_data.c
 * @brief   内嵌 400x300 演示位图 (15000 字节) —— tools/gen_demo_image.py 自动生成
 */
#include "image_data.h"

const uint8_t PL_DEMO_IMAGE[PL_DEMO_IMG_BYTES] = {
""")
        for i in range(0, IMG_BYTES, 24):
            chunk = bits[i:i + 24]
            f.write("    " + ", ".join("0x%02X" % b for b in chunk) + ",\n")
        f.write("};\n")

    print("demo image : %dx%d, %d bytes" % (IMG_W, IMG_H, IMG_BYTES))
    print("preview    : %s" % preview)
    print("written    : %s" % c_path)
    print("written    : %s" % h_path)


if __name__ == "__main__":
    main()