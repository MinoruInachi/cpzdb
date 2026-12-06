#!/usr/bin/env python3
# ランチャー用アイコン (カード型データベース) を生成する。要 Pillow。
#   python3 scripts/make_icon.py
from pathlib import Path
from PIL import Image, ImageDraw

OUT = Path(__file__).resolve().parent.parent / "APPLaunch" / "share" / "images"


def draw(size):
    s = 4  # 4 倍で描いて縮小する (アンチエイリアス)
    W = size * s
    im = Image.new("RGBA", (W, W), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    u = W / 100.0

    def box(x0, y0, x1, y1, r, fill):
        d.rounded_rectangle([x0 * u, y0 * u, x1 * u, y1 * u], radius=r * u, fill=fill)

    # 後ろのカード 2 枚
    box(26, 10, 92, 62, 7, (46, 160, 150, 255))
    box(17, 21, 83, 73, 7, (62, 196, 120, 255))
    # 手前のカード
    box(8, 33, 76, 92, 7, (236, 240, 224, 255))
    box(8, 33, 76, 47, 7, (255, 196, 40, 255))
    d.rectangle([8 * u, 40 * u, 76 * u, 47 * u], fill=(255, 196, 40, 255))
    # 項目名と値の罫線
    for i, y in enumerate((55, 66, 77)):
        box(15, y, 30, y + 5, 2.5, (120, 132, 110, 255))
        box(35, y, 68 - i * 8, y + 5, 2.5, (60, 70, 56, 255))
    return im.resize((size, size), Image.LANCZOS)


OUT.mkdir(parents=True, exist_ok=True)
for size in (100, 80):
    draw(size).save(OUT / f"cpzdb_{size}.png")
    print(OUT / f"cpzdb_{size}.png")
