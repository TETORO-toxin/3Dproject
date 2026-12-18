"""タイトルメニューの選択表示画像を生成する。

斜めに切り欠いた帯状のバナーで、楕円の発光ではなく鋭い輪郭で
選択中を示す。黒地に金の上辺、赤い下辺、左端のハザード風の
刻みと右端の速度線で、ロゴの荒々しさとステージの色に合わせる。
公式素材は使わない自作描画。

使い方: python tools/generate_title_selection.py
必要: Pillow (pip install Pillow)

生成先は assets/ui/title_selection.png。画像ファイルが無くても
初期表示できるよう、減色PNGをBase64化した
App/TitleSelectionImage.h もあわせて再生成する。ゲームは
エディタで付け替えた画像を優先し、空欄・読めない場合は
この埋め込み画像を使う。
"""

import base64
import io
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

WIDTH = 1024
HEIGHT = 160
SS = 4  # スーパーサンプリング倍率（縮小して輪郭を滑らかにする）

GOLD = (255, 205, 70)
GOLD_BRIGHT = (255, 236, 160)
RED = (235, 45, 45)
TEAL = (0, 215, 190)


def banner_polygon(inset=0):
    """斜めに切り欠いた帯の輪郭。左は鋭く、右は斜めに落とす。"""
    return [
        (70 + inset, 34 + inset),
        (968 - inset, 20 + inset),
        (916 - inset, 126 - inset),
        (24 + inset, 140 - inset),
    ]


def draw_selection():
    image = Image.new("RGBA", (WIDTH * SS, HEIGHT * SS), (0, 0, 0, 0))

    # 帯と同じ形の発光。楕円ではなく輪郭に沿って光らせる。
    glow = Image.new("RGBA", image.size, (0, 0, 0, 0))
    glow_draw = ImageDraw.Draw(glow)
    glow_draw.polygon(
        [(x * SS, y * SS) for x, y in banner_polygon(-6)],
        fill=GOLD + (110,))
    glow = glow.filter(ImageFilter.GaussianBlur(10 * SS))
    image.alpha_composite(glow)

    # 帯本体。左から右へ暗い赤みのある黒から透明へ抜ける。
    body = Image.new("RGBA", image.size, (0, 0, 0, 0))
    body_draw = ImageDraw.Draw(body)
    for x in range(WIDTH):
        rate = x / WIDTH
        # 右端は背景へ溶けるよう薄くする。
        alpha = int(205 * (1.0 - 0.55 * max(0.0, rate - 0.55) / 0.45))
        red = int(38 - 22 * rate)
        green = int(16 - 6 * rate)
        blue = int(20 + 4 * rate)
        body_draw.line([(x * SS, 0), (x * SS, HEIGHT * SS)],
                       fill=(red, green, blue, alpha), width=SS)
    mask = Image.new("L", image.size, 0)
    ImageDraw.Draw(mask).polygon(
        [(x * SS, y * SS) for x, y in banner_polygon()], fill=255)
    body.putalpha(Image.composite(body.getchannel("A"),
                                  Image.new("L", image.size, 0), mask))
    image.alpha_composite(body)

    draw = ImageDraw.Draw(image)
    points = banner_polygon()
    # 上辺は金、下辺は赤。斜めの輪郭をそのままなぞる。
    draw.line([(points[0][0] * SS, points[0][1] * SS),
               (points[1][0] * SS, points[1][1] * SS)],
              fill=GOLD + (255,), width=5 * SS)
    draw.line([(points[3][0] * SS, points[3][1] * SS),
               (points[2][0] * SS, points[2][1] * SS)],
              fill=RED + (255,), width=6 * SS)
    # 左端の鋭い切り込みを金で縁取る。
    draw.line([(points[3][0] * SS, points[3][1] * SS),
               (points[0][0] * SS, points[0][1] * SS)],
              fill=GOLD_BRIGHT + (255,), width=5 * SS)
    # 右端の下半分だけ青緑の細線で差し色を入れる。
    draw.line([(944 * SS, 74 * SS), (916 * SS, 126 * SS)],
              fill=TEAL + (220,), width=3 * SS)

    # 左側のハザード風の刻み。コインの置き場より左に寄せる。
    for i in range(3):
        x = 52 + i * 26
        draw.polygon(
            [(x * SS, 118 * SS), ((x + 13) * SS, 118 * SS),
             ((x + 25) * SS, 92 * SS), ((x + 12) * SS, 92 * SS)],
            fill=(RED if i == 1 else GOLD) + (235,))

    # 帯の中の斜めの傷。金属の擦れとして薄く入れる。
    for i, (x, length) in enumerate(
            [(210, 150), (430, 210), (660, 170), (820, 120)]):
        y = 52 + (i % 2) * 34
        draw.line([(x * SS, y * SS), ((x + length) * SS, (y - 12) * SS)],
                  fill=(255, 255, 255, 26), width=2 * SS)

    # 右端の速度線。跳弾の光の筋として金と青緑で抜ける。
    for i, (y, length, color) in enumerate(
            [(44, 86, GOLD_BRIGHT), (72, 118, GOLD), (100, 70, TEAL)]):
        x = 884 - i * 18
        draw.polygon(
            [(x * SS, y * SS), ((x + length) * SS, (y - 5) * SS),
             ((x + length - 16) * SS, (y + 3) * SS),
             ((x - 8) * SS, (y + 7) * SS)],
            fill=color + (200 - i * 45,))

    return image.resize((WIDTH, HEIGHT), Image.LANCZOS)


def write_header(root, png):
    encoded = base64.b64encode(png).decode("ascii")
    lines = [
        "﻿/// @file TitleSelectionImage.h",
        "/// @brief タイトルメニューの選択表示画像（埋め込み）。",
        "/// @details tools/generate_title_selection.py で生成する。",
        "///          エディタで付け替えた画像が無い場合に使う。",
        "",
        "#pragma once",
        "",
        "namespace TitleSelectionImage {",
        "",
        f"inline constexpr int kPngByteCount = {len(png)};",
        "inline constexpr const char* kPngBase64 =",
    ]
    for i in range(0, len(encoded), 76):
        lines.append(f'    "{encoded[i:i + 76]}"')
    lines[-1] += ";"
    lines += ["", "} // namespace TitleSelectionImage", ""]
    path = root / "App" / "TitleSelectionImage.h"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines), encoding="utf-8")
    return path


def main():
    root = Path(__file__).resolve().parent.parent
    image = draw_selection()
    # 埋め込み用に減色して容量を抑える。輪郭の滑らかさは保つ。
    quantized = image.quantize(colors=128, method=Image.FASTOCTREE)
    buffer = io.BytesIO()
    quantized.save(buffer, format="PNG", optimize=True)
    png = buffer.getvalue()

    asset = root / "assets" / "ui" / "title_selection.png"
    asset.parent.mkdir(parents=True, exist_ok=True)
    asset.write_bytes(png)
    print(f"selection image -> {asset} ({len(png)} bytes)")
    header = write_header(root, png)
    print(f"embedded header -> {header}")


if __name__ == "__main__":
    main()
