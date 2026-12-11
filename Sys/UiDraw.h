/// @file UiDraw.h
/// @brief HUD・リザルトで共有する2D描画ヘルパー。
/// @details 半透明パネル、斜め切り欠き、ネオン縁取り、影付き文字など、
///          画面表示の見た目をここへ集約し、呼び出し側は配置と数値だけを扱う。
///          各関数は描画後にブレンドモードを通常状態へ戻すため、
///          呼び出し側でブレンド状態を引き継ぐ前提にはしない。

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "DxLib.h"

namespace UiDraw {

/// @brief 文字の大きさと太さの階層。実ピクセル数は画面スケールで決まる。
enum class FontRole {
    Caption, ///< 補足ラベル・操作説明。
    Body,    ///< 数値や短いラベル。
    Heading, ///< パネル見出し・ウェーブ表示。
    Display, ///< ランク・JUSTなど強調表示。
    Hero,    ///< リザルトのタイトル。
};

/// @brief 文字を基準点のどちらへ伸ばすか。
enum class TextAlign {
    Left,
    Center,
    Right,
};

/// @brief 1280x720を基準にした画面レイアウト情報。
struct Layout {
    int screenWidth = 1280;
    int screenHeight = 720;
    float scale = 1.0f; ///< 基準解像度に対する倍率。

    /// @brief 基準解像度での長さを現在の画面に合わせて換算する。
    int Scale(float value) const
    {
        return static_cast<int>(std::round(value * scale));
    }
};

/// @brief 現在の描画先サイズからレイアウト情報を作る。
/// @details 縦横どちらか小さい方に合わせ、HUDが画面外へはみ出さないようにする。
inline Layout GetLayout()
{
    Layout layout;
    GetDrawScreenSize(&layout.screenWidth, &layout.screenHeight);
    if (layout.screenWidth <= 0 || layout.screenHeight <= 0) {
        layout.screenWidth = 1280;
        layout.screenHeight = 720;
    }
    const float scaleX = static_cast<float>(layout.screenWidth) / 1280.0f;
    const float scaleY = static_cast<float>(layout.screenHeight) / 720.0f;
    layout.scale = std::clamp(std::min(scaleX, scaleY), 0.55f, 1.75f);
    return layout;
}

// 色はシアン／マゼンタ／金を主役にし、土台は暗い青灰色で統一する。
inline unsigned int ColorPanel() { return GetColor(10, 18, 30); }
inline unsigned int ColorPanelLight() { return GetColor(22, 36, 54); }
inline unsigned int ColorCyan() { return GetColor(70, 230, 255); }
inline unsigned int ColorCyanDim() { return GetColor(40, 130, 165); }
inline unsigned int ColorMagenta() { return GetColor(255, 80, 200); }
inline unsigned int ColorMagentaDim() { return GetColor(165, 45, 130); }
inline unsigned int ColorGold() { return GetColor(255, 205, 70); }
inline unsigned int ColorGoldDark() { return GetColor(150, 105, 25); }
inline unsigned int ColorText() { return GetColor(235, 245, 252); }
inline unsigned int ColorMuted() { return GetColor(155, 175, 195); }
inline unsigned int ColorRed() { return GetColor(255, 70, 70); }
inline unsigned int ColorShadow() { return GetColor(2, 6, 12); }

namespace detail {

/// @brief 不透明度に応じてブレンドモードを設定する。
inline void SetAlpha(int alpha)
{
    const int clampedAlpha = std::clamp(alpha, 0, 255);
    if (clampedAlpha >= 255) {
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    } else {
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, clampedAlpha);
    }
}

/// @brief ブレンドモードを通常状態へ戻す。
inline void ResetBlend()
{
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

/// @brief フォントキャッシュの1件分。
struct FontCacheEntry {
    int size = 0;
    int thickness = 0;
    int handle = -1;
};

/// @brief 役割とスケールからフォントハンドルを取得する。
/// @details 解像度が変わるたびに作り直すと毎フレーム確保になるため、
///          サイズと太さをキーにキャッシュする。保持数は上限で抑え、
///          上限に達したら最も近いサイズを再利用する。
///          ハンドルは画面表示全体で共有し、アプリ終了まで保持する。
inline int GetFontHandle(FontRole role, float scale)
{
    int baseSize = 16;
    int baseThickness = 4;
    switch (role) {
    case FontRole::Caption:
        baseSize = 13;
        baseThickness = 3;
        break;
    case FontRole::Body:
        baseSize = 16;
        baseThickness = 4;
        break;
    case FontRole::Heading:
        baseSize = 22;
        baseThickness = 5;
        break;
    case FontRole::Display:
        baseSize = 36;
        baseThickness = 7;
        break;
    case FontRole::Hero:
        baseSize = 56;
        baseThickness = 8;
        break;
    }
    const int size = std::max(10, static_cast<int>(std::round(baseSize * scale)));
    const int thickness =
        std::max(2, static_cast<int>(std::round(baseThickness * scale)));

    static std::array<FontCacheEntry, 24> cache{};
    static size_t cacheCount = 0;
    for (size_t i = 0; i < cacheCount; ++i) {
        if (cache[i].size == size && cache[i].thickness == thickness) {
            return cache[i].handle;
        }
    }
    if (cacheCount >= cache.size()) {
        // ウィンドウサイズ変更を繰り返しても際限なく増やさない。
        size_t nearestIndex = 0;
        int nearestDifference = 1 << 30;
        for (size_t i = 0; i < cacheCount; ++i) {
            const int difference = std::abs(cache[i].size - size);
            if (difference < nearestDifference) {
                nearestDifference = difference;
                nearestIndex = i;
            }
        }
        return cache[nearestIndex].handle;
    }
    const int handle = CreateFontToHandle("Meiryo UI", size, thickness,
                                          DX_FONTTYPE_ANTIALIASING_8X8);
    cache[cacheCount] = {size, thickness, handle};
    ++cacheCount;
    return handle;
}

} // namespace detail

/// @brief 文字列の描画幅を取得する。中央・右寄せの計算に使う。
inline int TextWidth(const char* text, FontRole role, float scale)
{
    if (text == nullptr) {
        return 0;
    }
    const int handle = detail::GetFontHandle(role, scale);
    const int length = static_cast<int>(std::strlen(text));
    if (handle == -1) {
        return GetDrawStringWidth(text, length);
    }
    return GetDrawStringWidthToHandle(text, length, handle);
}

/// @brief 影付き文字を描画する。
/// @param x 基準点のX座標。alignに応じて左端・中央・右端になる。
/// @param alpha 不透明度（0〜255）。
inline void DrawText(int x, int y, const char* text, unsigned int color,
                     FontRole role, float scale, int alpha = 255,
                     TextAlign align = TextAlign::Left)
{
    if (text == nullptr || alpha <= 0) {
        return;
    }
    int drawX = x;
    if (align != TextAlign::Left) {
        const int width = TextWidth(text, role, scale);
        drawX = align == TextAlign::Center ? x - width / 2 : x - width;
    }
    const int handle = detail::GetFontHandle(role, scale);
    const int shadowOffset = std::max(1, static_cast<int>(std::round(2.0f * scale)));

    // 明るい背景の上でも読めるよう、まず影を落としてから本体を描く。
    detail::SetAlpha(alpha * 3 / 4);
    if (handle == -1) {
        DrawString(drawX + shadowOffset, y + shadowOffset, text, ColorShadow());
    } else {
        DrawStringToHandle(drawX + shadowOffset, y + shadowOffset, text,
                           ColorShadow(), handle);
    }
    detail::SetAlpha(alpha);
    if (handle == -1) {
        DrawString(drawX, y, text, color);
    } else {
        DrawStringToHandle(drawX, y, text, color, handle);
    }
    detail::ResetBlend();
}

/// @brief 書式付きの影付き文字を描画する。作業用バッファはスタック上に取る。
inline void DrawTextFormat(int x, int y, unsigned int color, FontRole role,
                           float scale, int alpha, TextAlign align,
                           const char* format, ...)
{
    char buffer[160];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    DrawText(x, y, buffer, color, role, scale, alpha, align);
}

/// @brief 斜めの四辺形を塗る。アクセントバーやゲージの部品に使う。
/// @param slant 上辺を右へずらす量。下辺は左へ同じだけずれる。
inline void DrawSlantedQuad(int x, int y, int width, int height, int slant,
                            unsigned int color, int alpha)
{
    if (width <= 0 || height <= 0 || alpha <= 0) {
        return;
    }
    const int clampedSlant = std::clamp(slant, 0, width / 2);
    detail::SetAlpha(alpha);
    DrawQuadrangleAA(static_cast<float>(x + clampedSlant), static_cast<float>(y),
                     static_cast<float>(x + width), static_cast<float>(y),
                     static_cast<float>(x + width - clampedSlant),
                     static_cast<float>(y + height), static_cast<float>(x),
                     static_cast<float>(y + height), color, TRUE);
    detail::ResetBlend();
}

/// @brief 角を斜めに切り欠いた半透明パネルを描画する。
/// @param cut 切り欠きの大きさ。
/// @param fillAlpha 塗りの不透明度。縁取りは別に指定できる。
inline void DrawSlantedPanel(int x, int y, int width, int height, int cut,
                             unsigned int fillColor, int fillAlpha,
                             unsigned int edgeColor, int edgeAlpha)
{
    if (width <= 0 || height <= 0) {
        return;
    }
    const int clampedCut =
        std::clamp(cut, 0, std::min(width, height) / 2);
    // 切り欠き付き六角形の頂点。時計回りに並べる。
    const std::array<float, 6> pointX = {
        static_cast<float>(x + clampedCut), static_cast<float>(x + width),
        static_cast<float>(x + width), static_cast<float>(x + width - clampedCut),
        static_cast<float>(x), static_cast<float>(x)};
    const std::array<float, 6> pointY = {
        static_cast<float>(y), static_cast<float>(y),
        static_cast<float>(y + height - clampedCut),
        static_cast<float>(y + height), static_cast<float>(y + height),
        static_cast<float>(y + clampedCut)};

    if (fillAlpha > 0) {
        detail::SetAlpha(fillAlpha);
        // 凸多角形なので、先頭頂点からの扇形分割で塗れる。
        for (int i = 1; i + 1 < 6; ++i) {
            DrawTriangleAA(pointX[0], pointY[0], pointX[i], pointY[i],
                           pointX[i + 1], pointY[i + 1], fillColor, TRUE);
        }
    }
    if (edgeAlpha > 0) {
        detail::SetAlpha(edgeAlpha);
        for (int i = 0; i < 6; ++i) {
            const int next = (i + 1) % 6;
            DrawLineAA(pointX[i], pointY[i], pointX[next], pointY[next],
                       edgeColor, 1.6f);
        }
    }
    detail::ResetBlend();
}

/// @brief 斜め端のゲージを描画する。
/// @param rate 0.0〜1.0の充填率。
/// @param segmentCount 目盛りの分割数。0で目盛りなし。
inline void DrawGauge(int x, int y, int width, int height, float rate,
                      unsigned int fillColor, int alpha = 255,
                      int segmentCount = 0)
{
    if (width <= 0 || height <= 0 || alpha <= 0) {
        return;
    }
    const float clampedRate = std::clamp(rate, 0.0f, 1.0f);
    const int slant = std::min(height / 2, width / 4);
    const float left = static_cast<float>(x);
    const float top = static_cast<float>(y);
    const float bottom = static_cast<float>(y + height);
    const float span = static_cast<float>(width - slant);

    // 土台は暗く沈め、充填部分だけが光って見えるようにする。
    DrawSlantedQuad(x, y, width, height, slant, ColorPanel(), alpha * 3 / 4);

    if (clampedRate > 0.0f) {
        const float fillTopRight = left + slant + span * clampedRate;
        const float fillBottomRight = left + span * clampedRate;
        detail::SetAlpha(alpha);
        DrawQuadrangleAA(left + slant, top, fillTopRight, top, fillBottomRight,
                         bottom, left, bottom, fillColor, TRUE);
        // 上半分へ白を薄く重ね、金属バーのような艶を出す。
        detail::SetAlpha(alpha / 3);
        DrawQuadrangleAA(left + slant, top, fillTopRight, top,
                         fillBottomRight + slant * 0.5f, top + height * 0.5f,
                         left + slant * 0.5f, top + height * 0.5f,
                         GetColor(255, 255, 255), TRUE);
        // 先端を明るくし、現在値の位置を目で追えるようにする。
        detail::SetAlpha(alpha);
        DrawLineAA(fillTopRight, top, fillBottomRight, bottom,
                   GetColor(255, 255, 255), 2.0f);
        detail::ResetBlend();
    }

    if (segmentCount > 1) {
        detail::SetAlpha(alpha * 2 / 3);
        for (int i = 1; i < segmentCount; ++i) {
            const float tickX = left + span * static_cast<float>(i) /
                                           static_cast<float>(segmentCount);
            DrawLineAA(tickX + slant, top, tickX, bottom, ColorShadow(), 1.2f);
        }
        detail::ResetBlend();
    }

    // 外枠は充填色の暗い版ではなく青灰色で締め、色数を増やさない。
    detail::SetAlpha(alpha * 4 / 5);
    DrawLineAA(left + slant, top, left + width, top, ColorMuted(), 1.2f);
    DrawLineAA(left + width, top, left + width - slant, bottom, ColorMuted(),
               1.2f);
    DrawLineAA(left + width - slant, bottom, left, bottom, ColorMuted(), 1.2f);
    DrawLineAA(left, bottom, left + slant, top, ColorMuted(), 1.2f);
    detail::ResetBlend();
}

/// @brief ダイヤ型マーカーを描画する。ロックオンやウェーブの目印に使う。
inline void DrawDiamond(int centerX, int centerY, int radius,
                        unsigned int color, bool isFilled, float thickness,
                        int alpha)
{
    if (radius <= 0 || alpha <= 0) {
        return;
    }
    const float cx = static_cast<float>(centerX);
    const float cy = static_cast<float>(centerY);
    const float r = static_cast<float>(radius);
    detail::SetAlpha(alpha);
    DrawQuadrangleAA(cx, cy - r, cx + r, cy, cx, cy + r, cx - r, cy, color,
                     isFilled ? TRUE : FALSE, thickness);
    detail::ResetBlend();
}

/// @brief 四隅のコーナーブラケットを描画する。対象を囲う照準表示に使う。
inline void DrawCornerBrackets(int centerX, int centerY, int halfWidth,
                               int halfHeight, int cornerLength,
                               unsigned int color, float thickness, int alpha)
{
    if (alpha <= 0) {
        return;
    }
    const int left = centerX - halfWidth;
    const int right = centerX + halfWidth;
    const int top = centerY - halfHeight;
    const int bottom = centerY + halfHeight;
    const int length = std::max(2, cornerLength);
    detail::SetAlpha(alpha);
    // 影を先に描き、明るい背景でもブラケットが沈まないようにする。
    for (int pass = 0; pass < 2; ++pass) {
        const int offset = pass == 0 ? 1 : 0;
        const unsigned int drawColor = pass == 0 ? ColorShadow() : color;
        const float x1 = static_cast<float>(left + offset);
        const float x2 = static_cast<float>(right + offset);
        const float y1 = static_cast<float>(top + offset);
        const float y2 = static_cast<float>(bottom + offset);
        const float len = static_cast<float>(length);
        DrawLineAA(x1, y1 + len, x1, y1, drawColor, thickness);
        DrawLineAA(x1, y1, x1 + len, y1, drawColor, thickness);
        DrawLineAA(x2 - len, y1, x2, y1, drawColor, thickness);
        DrawLineAA(x2, y1, x2, y1 + len, drawColor, thickness);
        DrawLineAA(x2, y2 - len, x2, y2, drawColor, thickness);
        DrawLineAA(x2, y2, x2 - len, y2, drawColor, thickness);
        DrawLineAA(x1 + len, y2, x1, y2, drawColor, thickness);
        DrawLineAA(x1, y2, x1, y2 - len, drawColor, thickness);
    }
    detail::ResetBlend();
}

/// @brief 攻撃予告の警告マーカーを描画する。
/// @details 赤い三角に感嘆符を組み合わせ、単独の文字表示にしない。
inline void DrawWarningMarker(int centerX, int centerY, int size, int alpha)
{
    if (size <= 0 || alpha <= 0) {
        return;
    }
    const float cx = static_cast<float>(centerX);
    const float cy = static_cast<float>(centerY);
    const float half = static_cast<float>(size);
    detail::SetAlpha(alpha / 3);
    DrawTriangleAA(cx, cy - half, cx + half, cy + half * 0.8f, cx - half,
                   cy + half * 0.8f, ColorRed(), TRUE);
    detail::SetAlpha(alpha);
    DrawTriangleAA(cx, cy - half, cx + half, cy + half * 0.8f, cx - half,
                   cy + half * 0.8f, ColorRed(), FALSE,
                   std::max(1.6f, half * 0.16f));
    // 感嘆符は線と点で描き、フォントの大きさに依存させない。
    DrawLineAA(cx, cy - half * 0.35f, cx, cy + half * 0.25f,
               GetColor(255, 235, 235), std::max(2.0f, half * 0.22f));
    DrawCircleAA(cx, cy + half * 0.52f, std::max(1.6f, half * 0.14f), 12,
                 GetColor(255, 235, 235), TRUE);
    detail::ResetBlend();
}

/// @brief 金貨アイコンを描画する。
/// @param isAvailable 所持中かどうか。
/// @param isRecharging 次に回復するコインかどうか。
/// @param rechargeRate 回復の進み具合（0.0〜1.0）。扇形と外周で示す。
inline void DrawCoinIcon(int centerX, int centerY, int radius, bool isAvailable,
                         bool isRecharging, float rechargeRate, int alpha)
{
    if (radius <= 2 || alpha <= 0) {
        return;
    }
    const float cx = static_cast<float>(centerX);
    const float cy = static_cast<float>(centerY);
    const float r = static_cast<float>(radius);
    const float clampedRate = std::clamp(rechargeRate, 0.0f, 1.0f);

    // 影と外縁で、平たい円ではなく硬貨の厚みを感じさせる。
    detail::SetAlpha(alpha / 2);
    DrawCircleAA(cx + r * 0.12f, cy + r * 0.18f, r, 32, ColorShadow(), TRUE);
    detail::SetAlpha(alpha);
    DrawCircleAA(cx, cy, r, 32,
                 isAvailable ? ColorGoldDark() : GetColor(52, 62, 78), TRUE);
    DrawCircleAA(cx, cy, r * 0.86f, 32,
                 isAvailable ? ColorGold() : GetColor(24, 34, 48), TRUE);

    if (!isAvailable && isRecharging && clampedRate > 0.0f) {
        // 回復分を扇形で塗り、残り時間の目安を一目で分かるようにする。
        const int segmentCount = std::max(1, static_cast<int>(clampedRate * 28.0f));
        const float startAngle = -1.5707963f;
        const float sweepAngle = 6.2831853f * clampedRate;
        detail::SetAlpha(alpha * 3 / 4);
        for (int i = 0; i < segmentCount; ++i) {
            const float angle1 = startAngle + sweepAngle * static_cast<float>(i) /
                                                  static_cast<float>(segmentCount);
            const float angle2 =
                startAngle + sweepAngle * static_cast<float>(i + 1) /
                                 static_cast<float>(segmentCount);
            DrawTriangleAA(cx, cy, cx + std::cos(angle1) * r * 0.86f,
                           cy + std::sin(angle1) * r * 0.86f,
                           cx + std::cos(angle2) * r * 0.86f,
                           cy + std::sin(angle2) * r * 0.86f, ColorGold(), TRUE);
        }
        // 外周の進捗リングは、扇形が小さい間でも動きを伝える。
        detail::SetAlpha(alpha);
        const float ringThickness = std::max(2.0f, r * 0.16f);
        for (int i = 0; i < segmentCount; ++i) {
            const float angle1 = startAngle + sweepAngle * static_cast<float>(i) /
                                                  static_cast<float>(segmentCount);
            const float angle2 =
                startAngle + sweepAngle * static_cast<float>(i + 1) /
                                 static_cast<float>(segmentCount);
            DrawLineAA(cx + std::cos(angle1) * (r - ringThickness * 0.5f),
                       cy + std::sin(angle1) * (r - ringThickness * 0.5f),
                       cx + std::cos(angle2) * (r - ringThickness * 0.5f),
                       cy + std::sin(angle2) * (r - ringThickness * 0.5f),
                       GetColor(255, 240, 180), ringThickness);
        }
    }

    // 内側の模様。ダイヤと四つの鋲で金貨らしく見せる。
    const unsigned int patternColor =
        isAvailable ? ColorGoldDark() : GetColor(95, 110, 130);
    detail::SetAlpha(alpha);
    DrawCircleAA(cx, cy, r * 0.66f, 32, patternColor, FALSE,
                 std::max(1.4f, r * 0.1f));
    DrawDiamond(centerX, centerY, std::max(3, static_cast<int>(r * 0.34f)),
                patternColor, isAvailable, std::max(1.4f, r * 0.1f), alpha);
    detail::SetAlpha(alpha);
    for (int i = 0; i < 4; ++i) {
        const float angle = 0.7853982f + static_cast<float>(i) * 1.5707963f;
        DrawCircleAA(cx + std::cos(angle) * r * 0.66f,
                     cy + std::sin(angle) * r * 0.66f,
                     std::max(1.2f, r * 0.09f), 10, patternColor, TRUE);
    }
    if (isAvailable) {
        // 左上の反射光で金属の艶を出す。
        detail::SetAlpha(alpha / 2);
        DrawCircleAA(cx - r * 0.34f, cy - r * 0.38f, r * 0.2f, 16,
                     GetColor(255, 252, 225), TRUE);
    }
    detail::ResetBlend();
}

/// @brief 照準を描画する。中央のダイヤと四方向の刻みで構成する。
inline void DrawCrosshair(int centerX, int centerY, int gap, int length,
                          unsigned int color, float thickness, int alpha)
{
    if (alpha <= 0) {
        return;
    }
    const float cx = static_cast<float>(centerX);
    const float cy = static_cast<float>(centerY);
    const float inner = static_cast<float>(gap);
    const float outer = static_cast<float>(gap + length);
    detail::SetAlpha(alpha);
    for (int pass = 0; pass < 2; ++pass) {
        const float offset = pass == 0 ? 1.0f : 0.0f;
        const unsigned int drawColor = pass == 0 ? ColorShadow() : color;
        DrawLineAA(cx - outer + offset, cy + offset, cx - inner + offset,
                   cy + offset, drawColor, thickness);
        DrawLineAA(cx + inner + offset, cy + offset, cx + outer + offset,
                   cy + offset, drawColor, thickness);
        DrawLineAA(cx + offset, cy - outer + offset, cx + offset,
                   cy - inner + offset, drawColor, thickness);
        DrawLineAA(cx + offset, cy + inner + offset, cx + offset,
                   cy + outer + offset, drawColor, thickness);
    }
    detail::ResetBlend();
    DrawDiamond(centerX, centerY, std::max(3, gap / 2), color, false,
                thickness, alpha);
    detail::SetAlpha(alpha);
    DrawCircleAA(cx, cy, 1.6f, 10, color, TRUE);
    detail::ResetBlend();
}

/// @brief 画面端を暗く落とすビネットを描画する。
/// @param maxAlpha 最外周の不透明度。内側へ向けて滑らかに弱める。
inline void DrawVignette(int screenWidth, int screenHeight, unsigned int color,
                         int maxAlpha)
{
    if (screenWidth <= 0 || screenHeight <= 0 || maxAlpha <= 0) {
        return;
    }
    constexpr int kBandCount = 12;
    const int bandWidth = std::max(4, std::min(screenWidth, screenHeight) / 60);
    for (int i = 0; i < kBandCount; ++i) {
        const float rate = 1.0f - static_cast<float>(i) /
                                      static_cast<float>(kBandCount);
        const int alpha = static_cast<int>(maxAlpha * rate * rate);
        if (alpha <= 0) {
            continue;
        }
        const int inset = i * bandWidth;
        detail::SetAlpha(alpha);
        DrawBox(inset, inset, screenWidth - inset, inset + bandWidth, color,
                TRUE);
        DrawBox(inset, screenHeight - inset - bandWidth, screenWidth - inset,
                screenHeight - inset, color, TRUE);
        DrawBox(inset, inset + bandWidth, inset + bandWidth,
                screenHeight - inset - bandWidth, color, TRUE);
        DrawBox(screenWidth - inset - bandWidth, inset + bandWidth,
                screenWidth - inset, screenHeight - inset - bandWidth, color,
                TRUE);
    }
    detail::ResetBlend();
}

} // namespace UiDraw
