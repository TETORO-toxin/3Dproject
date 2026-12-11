# -*- coding: utf-8 -*-
"""タイトルロゴ画像を C++ ヘッダへ埋め込む。

使い方:
    python tools/embed_title_logo.py [入力PNG] [出力ヘッダ]

既定では assets/ui/title_logo.png を読み、App/TitleLogoImage.h を書く。
ロゴ画像ファイルが配布物に無くてもタイトルへ表示できるよう、画像を
256色へ減色したPNGを Base64 文字列としてコードへ埋め込む。
減色には Pillow が必要（pip install Pillow）。
"""

import base64
import io
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
SOURCE = Path(sys.argv[1]) if len(sys.argv) > 1 else \
    ROOT / "assets" / "ui" / "title_logo.png"
OUTPUT = Path(sys.argv[2]) if len(sys.argv) > 2 else \
    ROOT / "App" / "TitleLogoImage.h"


def main():
    image = Image.open(SOURCE).convert("RGBA")
    # 表示サイズに対して十分な解像度のまま、色数だけ落として軽くする。
    quantized = image.quantize(colors=256, method=Image.FASTOCTREE)
    buffer = io.BytesIO()
    quantized.save(buffer, "PNG", optimize=True)
    png_bytes = buffer.getvalue()
    encoded = base64.b64encode(png_bytes).decode("ascii")
    chunks = [encoded[i:i + 100] for i in range(0, len(encoded), 100)]
    lines = [
        "﻿/// @file TitleLogoImage.h",
        "/// @brief タイトルロゴ画像の埋め込みデータ。",
        "/// @details ロゴ画像ファイルが無くても表示できるよう、透過PNGを",
        "///          256色へ減色し、Base64文字列として埋め込んでいる。",
        "///          再生成は tools/embed_title_logo.py で行う。",
        "",
        "#pragma once",
        "",
        "namespace TitleLogoImage {",
        "",
        "/// @brief 埋め込みロゴの横幅（ピクセル）。",
        f"inline constexpr int kWidth = {image.width};",
        "",
        "/// @brief 埋め込みロゴの高さ（ピクセル）。",
        f"inline constexpr int kHeight = {image.height};",
        "",
        "/// @brief 減色PNGのバイト数。",
        f"inline constexpr int kPngByteCount = {len(png_bytes)};",
        "",
        "/// @brief 減色PNGをBase64化した文字列。",
        "inline constexpr const char* kPngBase64 =",
    ]
    lines.extend(f'    "{chunk}"' for chunk in chunks)
    lines[-1] += ";"
    lines.extend(["", "} // namespace TitleLogoImage", ""])
    OUTPUT.write_text("\n".join(lines), encoding="utf-8")
    print(f"{SOURCE} ({image.width}x{image.height}) -> {OUTPUT} "
          f"(PNG {len(png_bytes)} bytes)")


if __name__ == "__main__":
    main()
