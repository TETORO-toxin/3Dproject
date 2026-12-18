"""キー表示画像（全39種）を生成する。

黒地に金の縁取りで、ポスターやゲームUIの雰囲気に合わせた自作描画。
公式アイコン素材は使わない。生成先は assets/ui/key_icons/ で、
config/tuning.json の ui.keyIcons が指す相対パスと一致させる。

使い方: python tools/generate_key_icons.py
必要: Pillow (pip install Pillow)

画像ファイルが無くても初期表示できるよう、減色PNGをBase64化した
Sys/KeyIconImages.h もあわせて再生成する。ゲームは設定パスの
ファイルが読めないときだけ、この埋め込み画像を使う。
"""

import base64
import io
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

HEIGHT = 128
SS = 4  # スーパーサンプリング倍率（縮小して輪郭を滑らかにする）

BLACK = (16, 16, 22, 242)
BODY = (34, 34, 44, 255)
GOLD = (232, 184, 75, 255)
GOLD_DIM = (150, 116, 48, 255)
WHITE = (245, 242, 235, 255)
RED = (216, 54, 54, 255)
CYAN = (110, 200, 225, 255)

FONT_CANDIDATES = (
    "C:/Windows/Fonts/arialbd.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
)


def load_font(size):
    for candidate in FONT_CANDIDATES:
        if Path(candidate).is_file():
            return ImageFont.truetype(candidate, size * SS)
    return ImageFont.load_default()


def canvas(width):
    return Image.new("RGBA", (width * SS, HEIGHT * SS), (0, 0, 0, 0))


def finish(image, width):
    return image.resize((width, HEIGHT), Image.LANCZOS)


def cap(draw, box, radius=26, fill=BLACK, outline=GOLD, width=6):
    x0, y0, x1, y1 = [v * SS for v in box]
    draw.rounded_rectangle(
        [x0, y0, x1, y1], radius=radius * SS, fill=fill,
        outline=outline, width=width * SS)
    # 内側の細い線と下端の赤いアクセントで、ポスターのタグ風にする。
    inset = 9 * SS
    draw.rounded_rectangle(
        [x0 + inset, y0 + inset, x1 - inset, y1 - inset],
        radius=max(4, radius - 8) * SS, outline=GOLD_DIM, width=2 * SS)
    draw.line([x0 + radius * SS, y1 - 3 * SS, x1 - radius * SS,
               y1 - 3 * SS], fill=RED, width=5 * SS)


def text(draw, center, label, size=54, fill=WHITE):
    font = load_font(size)
    draw.text((center[0] * SS, center[1] * SS), label, font=font,
              fill=fill, anchor="mm")


def line(draw, points, fill, width=13):
    draw.line([(x * SS, y * SS) for x, y in points], fill=fill,
              width=width * SS, joint="curve")


def face_button(symbol, color):
    image = canvas(HEIGHT)
    draw = ImageDraw.Draw(image)
    draw.ellipse([8 * SS, 8 * SS, 120 * SS, 120 * SS], fill=BODY,
                 outline=GOLD, width=6 * SS)
    if symbol == "cross":
        line(draw, [(42, 42), (86, 86)], color)
        line(draw, [(86, 42), (42, 86)], color)
    elif symbol == "circle":
        draw.ellipse([36 * SS, 36 * SS, 92 * SS, 92 * SS],
                     outline=color, width=13 * SS)
    elif symbol == "triangle":
        line(draw, [(64, 34), (94, 88), (34, 88), (64, 34)], color)
    elif symbol == "square":
        draw.rectangle([38 * SS, 38 * SS, 90 * SS, 90 * SS],
                       outline=color, width=13 * SS)
    return finish(image, HEIGHT)


def labelled_cap(label, width, size=54):
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    cap(draw, (6, 14, width - 6, HEIGHT - 14))
    text(draw, (width / 2, HEIGHT / 2 - 2), label, size)
    return finish(image, width)


def shoulder(label):
    width = 176
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    # 肩ボタンの台形。上面を少し窄めてトリガーらしくする。
    points = [(26, 22), (150, 22), (166, 106), (10, 106)]
    draw.polygon([(x * SS, y * SS) for x, y in points], fill=BODY)
    line(draw, points + [points[0]], GOLD, width=6)
    text(draw, (width / 2, 66), label, 56)
    return finish(image, width)


def stick(label):
    image = canvas(HEIGHT)
    draw = ImageDraw.Draw(image)
    draw.ellipse([10 * SS, 10 * SS, 118 * SS, 118 * SS], fill=BODY,
                 outline=GOLD, width=6 * SS)
    draw.ellipse([30 * SS, 30 * SS, 98 * SS, 98 * SS],
                 outline=GOLD_DIM, width=4 * SS)
    text(draw, (64, 64), label, 44)
    return finish(image, HEIGHT)


def small_pill(label, marks):
    width = 352 if len(label) > 6 else 312
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    cap(draw, (6, 26, width - 6, HEIGHT - 26), radius=38)
    if marks == "lines":
        for i in range(3):
            y = 48 + i * 16
            line(draw, [(34, y), (66, y)], GOLD, width=7)
    else:  # share風の点と線
        for cx, cy in ((36, 64), (62, 46), (62, 82)):
            draw.ellipse([(cx - 8) * SS, (cy - 8) * SS,
                          (cx + 8) * SS, (cy + 8) * SS], fill=GOLD)
        line(draw, [(36, 64), (62, 46)], GOLD, width=5)
        line(draw, [(36, 64), (62, 82)], GOLD, width=5)
    text(draw, ((width + 88) / 2, 62), label, 48)
    return finish(image, width)


def dpad(left_right_only=False):
    width = 192 if left_right_only else HEIGHT
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    cx = width / 2
    arm, half = 21, 52
    points = [(cx - arm, 64 - half), (cx + arm, 64 - half),
              (cx + arm, 64 - arm), (cx + half, 64 - arm),
              (cx + half, 64 + arm), (cx + arm, 64 + arm),
              (cx + arm, 64 + half), (cx - arm, 64 + half),
              (cx - arm, 64 + arm), (cx - half, 64 + arm),
              (cx - half, 64 - arm), (cx - arm, 64 - arm)]
    draw.polygon([(x * SS, y * SS) for x, y in points], fill=BODY)
    line(draw, points + [points[0]], GOLD, width=5)
    if left_right_only:
        line(draw, [(cx - 38, 64), (cx - 14, 64)], CYAN, width=9)
        line(draw, [(cx - 38, 64), (cx - 26, 52)], CYAN, width=9)
        line(draw, [(cx - 38, 64), (cx - 26, 76)], CYAN, width=9)
        line(draw, [(cx + 38, 64), (cx + 14, 64)], CYAN, width=9)
        line(draw, [(cx + 38, 64), (cx + 26, 52)], CYAN, width=9)
        line(draw, [(cx + 38, 64), (cx + 26, 76)], CYAN, width=9)
    else:
        draw.ellipse([(cx - 9) * SS, 55 * SS, (cx + 9) * SS, 73 * SS],
                     fill=GOLD)
    return finish(image, width)


def touchpad():
    width = 224
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    cap(draw, (8, 20, width - 8, HEIGHT - 20), radius=34)
    draw.rounded_rectangle([30 * SS, 38 * SS, (width - 30) * SS, 90 * SS],
                           radius=22 * SS, outline=CYAN, width=5 * SS)
    draw.ellipse([104 * SS, 56 * SS, 120 * SS, 72 * SS], fill=GOLD)
    return finish(image, width)


def two_caps(left, right):
    width = 256
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    for i, label in enumerate((left, right)):
        x = 6 + i * 128
        cap(draw, (x, 14, x + 116, HEIGHT - 14))
        text(draw, (x + 58, 62), label, 56)
    return finish(image, width)


def arrows(up_down):
    width = 192
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    cap(draw, (6, 14, width - 6, HEIGHT - 14))
    if up_down:
        line(draw, [(64, 92), (64, 40)], CYAN, width=11)
        line(draw, [(64, 36), (46, 58)], CYAN, width=11)
        line(draw, [(64, 36), (82, 58)], CYAN, width=11)
        line(draw, [(128, 36), (128, 88)], GOLD, width=11)
        line(draw, [(128, 92), (110, 70)], GOLD, width=11)
        line(draw, [(128, 92), (146, 70)], GOLD, width=11)
    else:
        line(draw, [(84, 46), (36, 46)], CYAN, width=11)
        line(draw, [(32, 46), (54, 28)], CYAN, width=11)
        line(draw, [(32, 46), (54, 64)], CYAN, width=11)
        line(draw, [(108, 82), (156, 82)], GOLD, width=11)
        line(draw, [(160, 82), (138, 64)], GOLD, width=11)
        line(draw, [(160, 82), (138, 100)], GOLD, width=11)
    return finish(image, width)


def wasd():
    width = 320
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    layout = (("W", 116, 6), ("A", 12, 66), ("S", 116, 66),
              ("D", 220, 66))
    for label, x, y in layout:
        cap(draw, (x, y, x + 88, y + 56), radius=16, width=5)
        text(draw, (x + 44, y + 27), label, 40)
    return finish(image, width)


def mouse(kind):
    width = 232 if kind == "tab" else HEIGHT
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    cx = 64 if kind != "tab" else 168
    body = [cx - 38, 10, cx + 38, 118]
    draw.rounded_rectangle([v * SS for v in body], radius=38 * SS,
                           fill=BODY, outline=GOLD, width=6 * SS)
    if kind in ("left", "tab"):
        draw.pieslice([(cx - 38) * SS, 10 * SS, cx * SS, 86 * SS],
                      180, 270, fill=GOLD)
        draw.rectangle([(cx - 38) * SS, 48 * SS, cx * SS, 62 * SS],
                       fill=GOLD)
    if kind == "right":
        draw.pieslice([cx * SS, 10 * SS, (cx + 38) * SS, 86 * SS],
                      270, 360, fill=GOLD)
        draw.rectangle([cx * SS, 48 * SS, (cx + 38) * SS, 62 * SS],
                       fill=GOLD)
    line(draw, [(cx, 14), (cx, 62)], GOLD_DIM, width=4)
    if kind == "wheel":
        draw.rounded_rectangle([(cx - 8) * SS, 28 * SS, (cx + 8) * SS,
                                58 * SS], radius=8 * SS, fill=CYAN)
        line(draw, [(cx + 30, 30), (cx + 30, 52)], CYAN, width=7)
        line(draw, [(cx + 30, 26), (cx + 20, 40)], CYAN, width=7)
        line(draw, [(cx + 30, 26), (cx + 40, 40)], CYAN, width=7)
        line(draw, [(cx + 30, 76), (cx + 30, 98)], GOLD, width=7)
        line(draw, [(cx + 30, 102), (cx + 20, 88)], GOLD, width=7)
        line(draw, [(cx + 30, 102), (cx + 40, 88)], GOLD, width=7)
    else:
        draw.rounded_rectangle([(cx - 6) * SS, 30 * SS, (cx + 6) * SS,
                                52 * SS], radius=6 * SS, fill=WHITE)
    if kind == "hover":
        # カーソル矢印を重ねる。
        points = [(78, 66), (78, 112), (92, 98), (100, 118),
                  (112, 112), (104, 94), (120, 94)]
        draw.polygon([(x * SS, y * SS) for x, y in points], fill=WHITE,
                     outline=BLACK)
    if kind == "tab":
        cap(draw, (8, 30, 116, 98), radius=16, width=5)
        text(draw, (62, 62), "TAB", 38)
    return finish(image, width)


def analog_stick(side):
    """倒せるアナログスティック。傾けたつまみと方向矢印で示す。"""
    width = 160
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    cx, cy = width / 2, HEIGHT / 2
    # 台座のリング
    draw.ellipse([(cx - 52) * SS, (cy - 52) * SS,
                  (cx + 52) * SS, (cy + 52) * SS],
                 fill=BODY, outline=GOLD, width=6 * SS)
    draw.ellipse([(cx - 40) * SS, (cy - 40) * SS,
                  (cx + 40) * SS, (cy + 40) * SS],
                 outline=GOLD_DIM, width=3 * SS)
    # 倒し方向の矢印（上下左右）
    for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):
        tip = (cx + dx * 74, cy + dy * 60)
        base = (cx + dx * 64, cy + dy * 50)
        perp = (dy, dx)
        line(draw, [(base[0] + perp[0] * 8, base[1] + perp[1] * 8), tip,
                    (base[0] - perp[0] * 8, base[1] - perp[1] * 8)],
             CYAN, width=7)
    # 右上へ倒したつまみ
    kx, ky = cx + 16, cy - 16
    draw.ellipse([(kx - 30) * SS, (ky - 30) * SS,
                  (kx + 30) * SS, (ky + 30) * SS],
                 fill=(52, 52, 66, 255), outline=GOLD, width=6 * SS)
    draw.ellipse([(kx - 19) * SS, (ky - 19) * SS,
                  (kx + 19) * SS, (ky + 19) * SS],
                 outline=GOLD_DIM, width=3 * SS)
    text(draw, (kx, ky), side, 36)
    return finish(image, width)


def circle_options():
    """○／Options の複合表示。"""
    width = 416
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    draw.ellipse([8 * SS, 8 * SS, 120 * SS, 120 * SS], fill=BODY,
                 outline=GOLD, width=6 * SS)
    draw.ellipse([36 * SS, 36 * SS, 92 * SS, 92 * SS],
                 outline=(255, 107, 107, 255), width=13 * SS)
    line(draw, [(132, 92), (164, 36)], GOLD, width=9)
    cap(draw, (176, 26, width - 6, HEIGHT - 26), radius=38)
    for i in range(3):
        y = 48 + i * 16
        line(draw, [(198, y), (226, y)], GOLD, width=7)
    text(draw, (320, 62), "Options", 38)
    return finish(image, width)


def mouse_move():
    """マウス移動。周囲の矢印で動かすことを示す。"""
    width = 176
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    cx = width / 2
    body = [cx - 34, 18, cx + 34, 110]
    draw.rounded_rectangle([v * SS for v in body], radius=34 * SS,
                           fill=BODY, outline=GOLD, width=6 * SS)
    line(draw, [(cx, 22), (cx, 64)], GOLD_DIM, width=4)
    draw.rounded_rectangle([(cx - 6) * SS, 34 * SS, (cx + 6) * SS,
                            56 * SS], radius=6 * SS, fill=WHITE)
    for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):
        tip = (cx + dx * 80, 64 + dy * 58)
        base = (cx + dx * 68, 64 + dy * 46)
        perp = (dy, dx)
        line(draw, [(base[0] + perp[0] * 9, base[1] + perp[1] * 9), tip,
                    (base[0] - perp[0] * 9, base[1] - perp[1] * 9)],
             CYAN, width=8)
    return finish(image, width)



def face_stick_combo(symbol, color, label):
    """○／L3・△／R3 の複合表示。"""
    width = 288
    image = canvas(width)
    draw = ImageDraw.Draw(image)
    draw.ellipse([8 * SS, 8 * SS, 120 * SS, 120 * SS], fill=BODY,
                 outline=GOLD, width=6 * SS)
    if symbol == "circle":
        draw.ellipse([36 * SS, 36 * SS, 92 * SS, 92 * SS],
                     outline=color, width=13 * SS)
    else:
        line(draw, [(64, 34), (94, 88), (34, 88), (64, 34)], color)
    line(draw, [(132, 92), (160, 36)], GOLD, width=9)
    draw.ellipse([168 * SS, 10 * SS, 280 * SS, 122 * SS], fill=BODY,
                 outline=GOLD, width=6 * SS)
    draw.ellipse([188 * SS, 30 * SS, 260 * SS, 102 * SS],
                 outline=GOLD_DIM, width=4 * SS)
    text(draw, (224, 66), label, 44)
    return finish(image, width)



def build_icons():
    return {
        "psCross": face_button("cross", (127, 178, 255, 255)),
        "psCircle": face_button("circle", (255, 107, 107, 255)),
        "psTriangle": face_button("triangle", (95, 214, 138, 255)),
        "psSquare": face_button("square", (255, 159, 208, 255)),
        "psL1": shoulder("L1"),
        "psR1": shoulder("R1"),
        "psL1R1": two_caps("L1", "R1"),
        "psL2": shoulder("L2"),
        "psR2": shoulder("R2"),
        "psL3": stick("L3"),
        "psR3": stick("R3"),
        "psLeftStick": analog_stick("L"),
        "psRightStick": analog_stick("R"),
        "psCircleOptions": circle_options(),
        "psCircleL3": face_stick_combo(
            "circle", (255, 107, 107, 255), "L3"),
        "psTriangleR3": face_stick_combo(
            "triangle", (95, 214, 138, 255), "R3"),
        "psOptions": small_pill("Options", "lines"),
        "psCreate": small_pill("Create", "share"),
        "psDpad": dpad(),
        "psDpadLeftRight": dpad(left_right_only=True),
        "psTouchpad": touchpad(),
        "keyEnter": labelled_cap("Enter", 240),
        "keyEsc": labelled_cap("ESC", 176),
        "keyArrowsUpDown": arrows(up_down=True),
        "keyArrowsLeftRight": arrows(up_down=False),
        "keyQE": two_caps("Q", "E"),
        "keySpace": labelled_cap("Space", 320),
        "keyShift": labelled_cap("Shift", 256),
        "keyF": labelled_cap("F", HEIGHT, 64),
        "keyR": labelled_cap("R", HEIGHT, 64),
        "keyG": labelled_cap("G", HEIGHT, 64),
        "keyQ": labelled_cap("Q", HEIGHT, 64),
        "keyWasd": wasd(),
        "mouseClick": mouse("left"),
        "mouseTabClick": mouse("tab"),
        "mouseRightClick": mouse("right"),
        "mouseHover": mouse("hover"),
        "mouseWheel": mouse("wheel"),
        "mouseMove": mouse_move(),
    }


def embedded_png(image):
    """埋め込み用に減色したPNGバイト列を返す。"""
    reduced = image.quantize(colors=96, method=Image.FASTOCTREE)
    buffer = io.BytesIO()
    reduced.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def write_header(root, icons):
    """Sys/KeyIconImages.h へ全アイコンをBase64で埋め込む。"""
    lines = [
        "/// @file KeyIconImages.h",
        "/// @brief キー表示画像の埋め込みデータ（全39種）。",
        "/// @details assets/ui/key_icons の画像ファイルが無くても",
        "///          初期表示できるよう、減色PNGをBase64文字列として",
        "///          埋め込んでいる。再生成は",
        "///          tools/generate_key_icons.py で行う。",
        "",
        "#pragma once",
        "",
        "namespace KeyIconImages {",
        "",
        "/// @brief 埋め込みキー表示画像1件分。",
        "struct EmbeddedIcon {",
        "    const char* id;        ///< ui.keyIcons のキーID。",
        "    int width;             ///< 横幅（ピクセル）。",
        "    int height;            ///< 高さ（ピクセル）。",
        "    int pngByteCount;      ///< 減色PNGのバイト数。",
        "    const char* pngBase64; ///< 減色PNGをBase64化した文字列。",
        "};",
        "",
        "/// @brief 全キー表示画像。IDは ui.keyIcons と一致させる。",
        "inline constexpr EmbeddedIcon kIcons[] = {",
    ]
    for icon_id, image in icons.items():
        png = embedded_png(image)
        encoded = base64.b64encode(png).decode("ascii")
        chunks = [encoded[i:i + 96]
                  for i in range(0, len(encoded), 96)]
        lines.append(
            f'    {{"{icon_id}", {image.width}, {image.height}, '
            f'{len(png)},')
        for index, chunk in enumerate(chunks):
            suffix = "}," if index == len(chunks) - 1 else ""
            lines.append(f'     "{chunk}"{suffix}')
    lines += ["};", "", "} // namespace KeyIconImages", ""]
    path = root / "Sys" / "KeyIconImages.h"
    path.write_text("\n".join(lines), encoding="utf-8-sig")
    return path


def main():
    root = Path(__file__).resolve().parents[1]
    folder = root / "assets" / "ui" / "key_icons"
    folder.mkdir(parents=True, exist_ok=True)
    icons = build_icons()
    for icon_id, image in icons.items():
        image.save(folder / f"{icon_id}.png", optimize=True)
    header = write_header(root, icons)
    print(f"{len(icons)} icons -> {folder}")
    print(f"embedded header -> {header}")


if __name__ == "__main__":
    main()
