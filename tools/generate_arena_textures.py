#!/usr/bin/env python3
"""アリーナ用タイル可能テクスチャを手続き生成する。

ゲーム本体は同じ考え方の生成を起動時に一度だけ行うため、生成した画像を
リポジトリへ置く必要はない。このスクリプトは質感の確認と再生成用で、
指定フォルダへ各材質のPNGと、2x2に並べた継ぎ目確認用の画像を書き出す。

使い方:
    python3 tools/generate_arena_textures.py [出力フォルダ]
"""

from __future__ import annotations

import math
import os
import sys

SIZE = 256


def hash01(seed: int) -> float:
    value = (seed + 0x9E3779B9) & 0xFFFFFFFF
    value = ((value ^ (value >> 16)) * 0x85EBCA6B) & 0xFFFFFFFF
    value = ((value ^ (value >> 13)) * 0xC2B2AE35) & 0xFFFFFFFF
    value ^= value >> 16
    return (value & 0xFFFFFF) / 16777215.0


def lattice(ix: int, iy: int, period: int, seed: int) -> float:
    return hash01(seed + (ix % period) * 374761393 + (iy % period) * 668265263)


def smooth(rate: float) -> float:
    return rate * rate * (3.0 - 2.0 * rate)


def value_noise(u: float, v: float, period: int, seed: int) -> float:
    """周期を持つ値ノイズ。u,v が整数境界で一致するためタイル可能。"""
    x = u * period
    y = v * period
    ix = math.floor(x)
    iy = math.floor(y)
    fx = smooth(x - ix)
    fy = smooth(y - iy)
    top = lattice(ix, iy, period, seed) * (1.0 - fx) + \
        lattice(ix + 1, iy, period, seed) * fx
    bottom = lattice(ix, iy + 1, period, seed) * (1.0 - fx) + \
        lattice(ix + 1, iy + 1, period, seed) * fx
    return top * (1.0 - fy) + bottom * fy


def fbm(u: float, v: float, seed: int, stretch_y: float = 1.0) -> float:
    total = 0.0
    weight = 0.0
    amplitude = 0.55
    for period in (4, 8, 16, 32, 64):
        total += amplitude * value_noise(u, v * stretch_y, period,
                                         seed + period * 131)
        weight += amplitude
        amplitude *= 0.55
    return total / weight


def clamp255(value: float) -> int:
    return max(0, min(255, int(value)))


def mix(first, second, rate: float):
    rate = max(0.0, min(1.0, rate))
    return tuple(first[i] + (second[i] - first[i]) * rate for i in range(3))


def seam(u: float, v: float, width: float = 0.012) -> float:
    """タイル境界のパネル継ぎ目。境界で対称なので継ぎ目が目立たない。"""
    du = min(u, 1.0 - u)
    dv = min(v, 1.0 - v)
    return max(0.0, 1.0 - min(du, dv) / width)


def bolt(u: float, v: float) -> float:
    """四隅のボルト。四隅はタイルで1つに集まる。"""
    du = min(u, 1.0 - u)
    dv = min(v, 1.0 - v)
    distance = math.hypot(du - 0.055, dv - 0.055)
    return max(0.0, 1.0 - distance / 0.028)


def material_pixel(name: str, u: float, v: float):
    grain = fbm(u, v, 101)
    fine = value_noise(u, v, 128, 777)
    blotch = fbm(u, v, 202)
    if name == "concrete":
        color = mix((92, 86, 78), (138, 130, 118), grain)
        color = mix(color, (70, 64, 58), max(0.0, blotch - 0.58) * 1.5)
        color = mix(color, (118, 92, 66), max(0.0, fbm(u, v, 303) - 0.62) * 1.2)
        pores = max(0.0, fine - 0.78) * 2.2
        color = mix(color, (52, 48, 44), pores)
        ridge = 1.0 - abs(2.0 * fbm(u, v, 404) - 1.0)
        color = mix(color, (58, 54, 50), max(0.0, ridge - 0.965) * 9.0)
        color = mix(color, (48, 45, 42), seam(u, v) * 0.55)
    elif name == "floor_plate":
        color = mix((58, 60, 62), (96, 98, 100), grain)
        # 菱形の滑り止め。周期パターンなのでタイル可能。
        tread = abs(((u * 8.0 + v * 8.0) % 1.0) - 0.5) + \
            abs(((u * 8.0 - v * 8.0) % 1.0) - 0.5)
        color = mix(color, (126, 128, 130), max(0.0, 0.42 - tread) * 1.1)
        color = mix(color, (112, 74, 48), max(0.0, blotch - 0.60) * 1.35)
        color = mix(color, (34, 34, 36), seam(u, v, 0.016) * 0.8)
        color = mix(color, (150, 152, 154), bolt(u, v) * 0.75)
        color = mix(color, (40, 40, 42), max(0.0, fine - 0.82) * 1.8)
    elif name == "rust_metal":
        color = mix((74, 66, 60), (112, 100, 90), grain)
        rust = fbm(u, v, 505)
        color = mix(color, (128, 70, 38), max(0.0, rust - 0.48) * 1.7)
        color = mix(color, (86, 44, 26), max(0.0, rust - 0.68) * 2.0)
        streak = fbm(u, v, 606, stretch_y=0.18)
        color = mix(color, (66, 40, 28), max(0.0, streak - 0.60) * 1.1)
        color = mix(color, (44, 38, 34), max(0.0, fine - 0.80) * 2.0)
        color = mix(color, (40, 36, 33), seam(u, v) * 0.45)
        color = mix(color, (140, 132, 122), bolt(u, v) * 0.45)
    elif name == "dark_metal":
        brushed = value_noise(u * 0.06, v, 64, 707)
        color = mix((54, 56, 58), (94, 97, 100), 0.35 * grain + 0.65 * brushed)
        color = mix(color, (96, 70, 50), max(0.0, blotch - 0.66) * 1.1)
        color = mix(color, (30, 34, 40), seam(u, v, 0.014) * 0.75)
        color = mix(color, (148, 156, 164), bolt(u, v) * 0.7)
        scratch = 1.0 - abs(2.0 * value_noise(u * 0.05, v, 32, 808) - 1.0)
        color = mix(color, (130, 138, 146), max(0.0, scratch - 0.96) * 8.0)
    elif name == "grate":
        color = mix((46, 50, 52), (86, 92, 94), grain)
        cell_u = (u * 6.0) % 1.0
        cell_v = (v * 6.0) % 1.0
        hole = 0.18 < cell_u < 0.82 and 0.18 < cell_v < 0.82
        if hole:
            color = mix((12, 13, 14), (30, 32, 34), fine)
        else:
            edge = min(cell_u, 1.0 - cell_u, cell_v, 1.0 - cell_v)
            color = mix(color, (138, 144, 146), max(0.0, 0.10 - edge) * 3.0)
            color = mix(color, (104, 68, 42), max(0.0, blotch - 0.62) * 1.2)
    elif name == "hazard":
        stripe = ((u + v) * 4.0) % 1.0
        color = (146, 108, 30) if stripe < 0.5 else (40, 38, 36)
        color = mix(color, (96, 88, 78), max(0.0, grain - 0.52) * 1.35)
        color = mix(color, (70, 48, 34), max(0.0, blotch - 0.62) * 1.3)
        color = mix(color, (52, 50, 48), max(0.0, fine - 0.84) * 2.4)
    else:
        raise ValueError(name)
    shade = 0.92 + 0.16 * fine
    return tuple(clamp255(channel * shade) for channel in color)


MATERIALS = ("concrete", "floor_plate", "rust_metal", "dark_metal",
             "grate", "hazard")


def render(name: str):
    return [[material_pixel(name, x / SIZE, y / SIZE) for x in range(SIZE)]
            for y in range(SIZE)]


def main() -> int:
    try:
        from PIL import Image
    except ImportError:
        print("Pillowが必要です: pip install pillow", file=sys.stderr)
        return 1
    output_dir = sys.argv[1] if len(sys.argv) > 1 else "arena_textures"
    os.makedirs(output_dir, exist_ok=True)
    sheet = Image.new("RGB", (SIZE * 2 * 3, SIZE * 2 * 2), (20, 20, 20))
    for index, name in enumerate(MATERIALS):
        pixels = render(name)
        image = Image.new("RGB", (SIZE, SIZE))
        image.putdata([pixel for row in pixels for pixel in row])
        image.save(os.path.join(output_dir, name + ".png"))
        # 2x2に並べて継ぎ目を確認できる形にする。
        for tile_y in range(2):
            for tile_x in range(2):
                sheet.paste(image, ((index % 3) * SIZE * 2 + tile_x * SIZE,
                                    (index // 3) * SIZE * 2 + tile_y * SIZE))
        print(name + ".png")
    sheet.save(os.path.join(output_dir, "contact_sheet.png"))
    print("contact_sheet.png")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
