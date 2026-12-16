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
#include <map>
#include <string>

#include "DxLib.h"
#include "TuningConfig.h"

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

// 色は非常灯の赤・警告の橙・金を主役にし、端末のティールを差し色にする。
// 土台は煤と錆を含んだ暗い暖灰色で統一する。
inline unsigned int ColorPanel() { return GetColor(18, 14, 13); }
inline unsigned int ColorPanelLight() { return GetColor(42, 32, 28); }
inline unsigned int ColorCyan() { return GetColor(0, 215, 190); }
inline unsigned int ColorCyanDim() { return GetColor(0, 125, 115); }
inline unsigned int ColorMagenta() { return GetColor(255, 72, 40); }
inline unsigned int ColorMagentaDim() { return GetColor(165, 42, 28); }
inline unsigned int ColorGold() { return GetColor(255, 205, 70); }
inline unsigned int ColorGoldDark() { return GetColor(150, 105, 25); }
inline unsigned int ColorText() { return GetColor(255, 240, 225); }
inline unsigned int ColorMuted() { return GetColor(190, 170, 155); }
inline unsigned int ColorRed() { return GetColor(255, 48, 38); }
inline unsigned int ColorShadow() { return GetColor(8, 4, 3); }

namespace detail {

/// @brief 現在描画中のUI要素の変換。BeginElementで設定する。
struct ElementState {
    bool isActive = false;
    bool isSuspended = false;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float scale = 1.0f;
    float opacity = 1.0f;
    int anchorX = 0;
    int anchorY = 0;
    TuningColor baseColor{18, 14, 13};
    TuningColor accentColor{0, 215, 190};
    std::string fontFamily;
    float fontSizeScale = 1.0f;
};

inline ElementState& CurrentElement()
{
    static ElementState state;
    return state;
}

inline const TuningConfig*& Tuning()
{
    static const TuningConfig* tuningConfig = nullptr;
    return tuningConfig;
}

inline bool IsTransformActive()
{
    const ElementState& state = CurrentElement();
    return state.isActive && !state.isSuspended;
}

/// @brief 要素の基準点を中心に座標を変換する。オフセットは画面スケール換算。
inline void TransformPoint(int& x, int& y)
{
    if (!IsTransformActive()) {
        return;
    }
    const ElementState& state = CurrentElement();
    const Layout layout = GetLayout();
    const float offsetX = state.offsetX * layout.scale;
    const float offsetY = state.offsetY * layout.scale;
    x = static_cast<int>(std::round(state.anchorX + offsetX +
                                    (x - state.anchorX) * state.scale));
    y = static_cast<int>(std::round(state.anchorY + offsetY +
                                    (y - state.anchorY) * state.scale));
}

inline int TransformSize(int size)
{
    if (!IsTransformActive()) {
        return size;
    }
    return std::max(1, static_cast<int>(
                           std::round(size * CurrentElement().scale)));
}

inline int TransformAlpha(int alpha)
{
    if (!IsTransformActive()) {
        return alpha;
    }
    return std::clamp(static_cast<int>(std::round(
                          alpha * CurrentElement().opacity)),
                      0, 255);
}

/// @brief 基調色・アクセント色への置き換え。既定色と一致するものだけ替える。
inline unsigned int TransformColor(unsigned int color)
{
    if (!IsTransformActive()) {
        return color;
    }
    const ElementState& state = CurrentElement();
    if (color == ColorPanel() || color == ColorPanelLight()) {
        return GetColor(state.baseColor.red, state.baseColor.green,
                        state.baseColor.blue);
    }
    const bool isAccent = color == ColorCyan() || color == ColorMagenta() ||
                          color == ColorGold();
    const bool isAccentDim = color == ColorCyanDim() ||
                             color == ColorMagentaDim() ||
                             color == ColorGoldDark();
    if (isAccent || isAccentDim) {
        const float rate = isAccent ? 1.0f : 0.6f;
        return GetColor(
            static_cast<int>(state.accentColor.red * rate),
            static_cast<int>(state.accentColor.green * rate),
            static_cast<int>(state.accentColor.blue * rate));
    }
    return color;
}

/// @brief 内部呼び出しで二重変換しないための一時停止。
struct ScopedSuspendTransform {
    bool wasSuspended;
    ScopedSuspendTransform()
        : wasSuspended(CurrentElement().isSuspended)
    {
        CurrentElement().isSuspended = true;
    }
    ~ScopedSuspendTransform() { CurrentElement().isSuspended = wasSuspended; }
};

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
    std::string family;
    int handle = -1;
};

/// @brief 役割に対応するフォントグループ設定。設定が無ければ既定値。
inline FontGroupTuning FontGroupForRole(FontRole role)
{
    const TuningConfig* tuningConfig = Tuning();
    if (tuningConfig == nullptr) {
        return FontGroupTuning{};
    }
    const UiTuning& ui = tuningConfig->GetValues().ui;
    switch (role) {
    case FontRole::Caption:
        return ui.captionFont;
    case FontRole::Body:
        return ui.hudFont;
    case FontRole::Heading:
    case FontRole::Display:
    case FontRole::Hero:
    default:
        return ui.headingFont;
    }
}

/// @brief 使うフォント名を決める。要素＞グループ＞全体＞既定の順。
inline std::string ResolveFontFamily(FontRole role)
{
    const FontGroupTuning group = FontGroupForRole(role);
    const ElementState& state = CurrentElement();
    if (state.isActive && !state.fontFamily.empty()) {
        return state.fontFamily;
    }
    if (!group.fontFamily.empty()) {
        return group.fontFamily;
    }
    const TuningConfig* tuningConfig = Tuning();
    if (tuningConfig != nullptr) {
        const UiTuning& ui = tuningConfig->GetValues().ui;
        if (!ui.fontFilePath.empty() && !ui.fontFileFamily.empty()) {
            return ui.fontFileFamily;
        }
        if (!ui.fontFamily.empty()) {
            return ui.fontFamily;
        }
    }
    return "Meiryo UI";
}

/// @brief 役割とスケールからフォントハンドルを取得する。
/// @details 解像度が変わるたびに作り直すと毎フレーム確保になるため、
///          サイズと太さをキーにキャッシュする。保持数は上限で抑え、
///          上限に達したら最も近いサイズを再利用する。
///          ハンドルは画面表示全体で共有し、アプリ終了まで保持する。
inline int GetFontHandle(FontRole role, float scale,
                         const std::string& family, float thicknessScale)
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
    const int thickness = std::max(
        1, static_cast<int>(std::round(baseThickness * scale *
                                       thicknessScale)));

    static std::array<FontCacheEntry, 48> cache{};
    static size_t cacheCount = 0;
    for (size_t i = 0; i < cacheCount; ++i) {
        if (cache[i].size == size && cache[i].thickness == thickness &&
            cache[i].family == family) {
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
    int handle = CreateFontToHandle(family.c_str(), size, thickness,
                                    DX_FONTTYPE_ANTIALIASING_8X8);
    if (handle == -1 && family != "Meiryo UI") {
        // 存在しないフォント名は既定へ戻す。
        handle = CreateFontToHandle("Meiryo UI", size, thickness,
                                    DX_FONTTYPE_ANTIALIASING_8X8);
    }
    cache[cacheCount] = {size, thickness, family, handle};
    ++cacheCount;
    return handle;
}

} // namespace detail

/// @brief 外部設定を借用する。フォントファイルがあれば読み込む。
inline void SetTuningConfig(const TuningConfig* tuningConfig)
{
    detail::Tuning() = tuningConfig;
#ifdef _WIN32
    static std::string loadedFontFile;
    if (tuningConfig != nullptr) {
        const std::string& fontFile =
            tuningConfig->GetValues().ui.fontFilePath;
        if (!fontFile.empty() && fontFile != loadedFontFile) {
            // 取り込んだフォントをこのプロセス内だけで使えるようにする。
            // 失敗した場合は既定フォントのまま進む。
            if (AddFontResourceExA(fontFile.c_str(), 0x10, nullptr) > 0) {
                loadedFontFile = fontFile;
            }
        }
    }
#endif
}

/// @brief UI要素の描画を開始する。表示しない設定なら false を返す。
/// @param anchorX 要素の拡大縮小の基準点X。
/// @param anchorY 要素の拡大縮小の基準点Y。
inline bool BeginElement(const UiElementTuning& element, int anchorX,
                         int anchorY)
{
    detail::ElementState& state = detail::CurrentElement();
    state.isActive = element.isVisible;
    state.isSuspended = false;
    state.offsetX = element.offsetX;
    state.offsetY = element.offsetY;
    state.scale = element.scale;
    state.opacity = element.opacity;
    state.anchorX = anchorX;
    state.anchorY = anchorY;
    state.baseColor = element.baseColor;
    state.accentColor = element.accentColor;
    state.fontFamily = element.fontFamily;
    state.fontSizeScale = element.fontSizeScale;
    return element.isVisible;
}

/// @brief UI要素の描画を終了し、変換を解除する。
inline void EndElement()
{
    detail::CurrentElement().isActive = false;
}

/// @brief 文字列の描画幅を取得する。中央・右寄せの計算に使う。
inline int TextWidth(const char* text, FontRole role, float scale)
{
    if (text == nullptr) {
        return 0;
    }
    const FontGroupTuning group = detail::FontGroupForRole(role);
    const int handle = detail::GetFontHandle(
        role, scale, detail::ResolveFontFamily(role), group.thicknessScale);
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
    const FontGroupTuning group = detail::FontGroupForRole(role);
    float fontScale = scale * group.sizeScale;
    const TuningConfig* tuningConfig = detail::Tuning();
    if (tuningConfig != nullptr) {
        fontScale *= tuningConfig->GetValues().ui.fontScale;
    }
    if (detail::IsTransformActive()) {
        fontScale *= detail::CurrentElement().scale *
                     detail::CurrentElement().fontSizeScale;
    }
    detail::TransformPoint(x, y);
    alpha = detail::TransformAlpha(alpha);
    color = detail::TransformColor(color);
    if (alpha <= 0) {
        return;
    }
    int drawX = x;
    if (align != TextAlign::Left) {
        const int width = TextWidth(text, role, fontScale);
        drawX = align == TextAlign::Center ? x - width / 2 : x - width;
    }
    const int handle = detail::GetFontHandle(
        role, fontScale, detail::ResolveFontFamily(role),
        group.thicknessScale);
    const auto drawAt = [handle, text](int drawPosX, int drawPosY,
                                       unsigned int drawColor) {
        if (handle == -1) {
            DrawString(drawPosX, drawPosY, text, drawColor);
        } else {
            DrawStringToHandle(drawPosX, drawPosY, text, drawColor, handle);
        }
    };
    // 縁取り。太さの分だけ周囲へずらして描く。
    const int outlineWidth =
        static_cast<int>(std::round(group.outlineWidth * fontScale));
    if (outlineWidth > 0) {
        detail::SetAlpha(alpha);
        const unsigned int outlineColor = GetColor(
            group.outlineColor.red, group.outlineColor.green,
            group.outlineColor.blue);
        for (int offsetY = -outlineWidth; offsetY <= outlineWidth; ++offsetY) {
            for (int offsetX = -outlineWidth; offsetX <= outlineWidth;
                 ++offsetX) {
                if (offsetX != 0 || offsetY != 0) {
                    drawAt(drawX + offsetX, y + offsetY, outlineColor);
                }
            }
        }
    }
    if (group.hasShadow) {
        const int shadowOffset =
            std::max(1, static_cast<int>(std::round(2.0f * fontScale)));
        detail::SetAlpha(alpha * 3 / 4);
        drawAt(drawX + shadowOffset, y + shadowOffset, ColorShadow());
    }
    detail::SetAlpha(alpha);
    drawAt(drawX, y, color);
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
    detail::TransformPoint(x, y);
    width = detail::TransformSize(width);
    height = detail::TransformSize(height);
    slant = detail::TransformSize(slant);
    alpha = detail::TransformAlpha(alpha);
    color = detail::TransformColor(color);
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
    detail::TransformPoint(x, y);
    width = detail::TransformSize(width);
    height = detail::TransformSize(height);
    cut = detail::TransformSize(cut);
    fillAlpha = detail::TransformAlpha(fillAlpha);
    edgeAlpha = detail::TransformAlpha(edgeAlpha);
    fillColor = detail::TransformColor(fillColor);
    edgeColor = detail::TransformColor(edgeColor);
    const TuningConfig* tuningConfig = detail::Tuning();
    if (tuningConfig != nullptr) {
        const UiTuning& ui = tuningConfig->GetValues().ui;
        cut = static_cast<int>(std::round(cut * ui.panelCornerCut));
        edgeAlpha = std::clamp(
            static_cast<int>(std::round(edgeAlpha * ui.panelEdgeStrength)),
            0, 255);
    }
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
    detail::TransformPoint(x, y);
    width = detail::TransformSize(width);
    height = detail::TransformSize(height);
    alpha = detail::TransformAlpha(alpha);
    fillColor = detail::TransformColor(fillColor);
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
    {
        const detail::ScopedSuspendTransform suspend;
        DrawSlantedQuad(x, y, width, height, slant,
                        detail::TransformColor(ColorPanel()), alpha * 3 / 4);
    }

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
    detail::TransformPoint(centerX, centerY);
    radius = detail::TransformSize(radius);
    alpha = detail::TransformAlpha(alpha);
    color = detail::TransformColor(color);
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
    detail::TransformPoint(centerX, centerY);
    halfWidth = detail::TransformSize(halfWidth);
    halfHeight = detail::TransformSize(halfHeight);
    cornerLength = detail::TransformSize(cornerLength);
    alpha = detail::TransformAlpha(alpha);
    color = detail::TransformColor(color);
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
    detail::TransformPoint(centerX, centerY);
    radius = detail::TransformSize(radius);
    alpha = detail::TransformAlpha(alpha);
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
                 isAvailable ? ColorGoldDark() : GetColor(72, 60, 52), TRUE);
    DrawCircleAA(cx, cy, r * 0.86f, 32,
                 isAvailable ? ColorGold() : GetColor(34, 28, 24), TRUE);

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
        isAvailable ? ColorGoldDark() : GetColor(130, 112, 96);
    detail::SetAlpha(alpha);
    DrawCircleAA(cx, cy, r * 0.66f, 32, patternColor, FALSE,
                 std::max(1.4f, r * 0.1f));
    {
        const detail::ScopedSuspendTransform suspend;
        DrawDiamond(centerX, centerY,
                    std::max(3, static_cast<int>(r * 0.34f)), patternColor,
                    isAvailable, std::max(1.4f, r * 0.1f), alpha);
    }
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
    detail::TransformPoint(centerX, centerY);
    gap = detail::TransformSize(gap);
    length = detail::TransformSize(length);
    alpha = detail::TransformAlpha(alpha);
    color = detail::TransformColor(color);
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
    {
        const detail::ScopedSuspendTransform suspend;
        DrawDiamond(centerX, centerY, std::max(3, gap / 2), color, false,
                    thickness, alpha);
    }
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


/// @brief キー表示文字から、エディタで画像を付けるキーIDを返す。
/// @details device: 0マウス 1キーボード 2コントローラー。
///          対応が無い文字は空文字列（文字表示のまま）。
inline const char* KeyIconIdForText(int device, const char* key)
{
    if (key == nullptr) {
        return "";
    }
    const std::string text(key);
    if (device == 2) {
        if (text == "×") return "psCross";
        if (text == "○") return "psCircle";
        if (text == "△") return "psTriangle";
        if (text == "□") return "psSquare";
        if (text == "L1") return "psL1";
        if (text == "R1") return "psR1";
        if (text == "L1／R1") return "psL1R1";
        if (text == "L2") return "psL2";
        if (text == "R2") return "psR2";
        if (text == "L3") return "psL3";
        if (text == "R3") return "psR3";
        if (text == "Options") return "psOptions";
        if (text == "Create") return "psCreate";
        if (text == "十字キー") return "psDpad";
        if (text == "←→") return "psDpadLeftRight";
        if (text == "タッチパッド") return "psTouchpad";
        return "";
    }
    if (device == 0) {
        if (text == "クリック") return "mouseClick";
        if (text == "タブをクリック") return "mouseTabClick";
        if (text == "右クリック") return "mouseRightClick";
        if (text == "ホバー") return "mouseHover";
        if (text == "ホイール") return "mouseWheel";
        if (text == "ESC") return "keyEsc";
        return "";
    }
    if (text == "Enter") return "keyEnter";
    if (text == "ESC") return "keyEsc";
    if (text == "↑↓") return "keyArrowsUpDown";
    if (text == "←→") return "keyArrowsLeftRight";
    if (text == "Q／E") return "keyQE";
    if (text == "Space") return "keySpace";
    if (text == "Shift") return "keyShift";
    if (text == "F") return "keyF";
    if (text == "R") return "keyR";
    if (text == "G") return "keyG";
    if (text == "Q") return "keyQ";
    if (text == "WASD") return "keyWasd";
    return "";
}

namespace detail {
struct KeyIconGraph {
    int handle = -1;
    int width = 0;
    int height = 0;
};
/// @brief キー表示画像の読み込み済みハンドル。パスごとに一度だけ読む。
inline std::map<std::string, KeyIconGraph>& KeyIconCache()
{
    static std::map<std::string, KeyIconGraph> cache;
    return cache;
}
} // namespace detail

/// @brief 設定されたキー表示画像を返す。未設定・読込失敗ならhandle=-1。
inline detail::KeyIconGraph KeyIconGraphFor(
    const TuningConfig* tuningConfig, int device, const char* key)
{
    if (tuningConfig == nullptr) {
        return {};
    }
    const char* iconId = KeyIconIdForText(device, key);
    if (iconId[0] == '\0') {
        return {};
    }
    const auto& paths = tuningConfig->GetValues().ui.keyIconPaths;
    const auto found = paths.find(iconId);
    if (found == paths.end() || found->second.empty()) {
        return {};
    }
    const std::string resolved =
        tuningConfig->ResolveAssetPath(found->second);
    auto& cache = detail::KeyIconCache();
    const auto cached = cache.find(resolved);
    if (cached != cache.end()) {
        return cached->second;
    }
    detail::KeyIconGraph graph;
    graph.handle = LoadGraph(resolved.c_str());
    if (graph.handle != -1) {
        GetGraphSize(graph.handle, &graph.width, &graph.height);
        if (graph.width <= 0 || graph.height <= 0) {
            DeleteGraph(graph.handle);
            graph = {};
        }
    }
    cache[resolved] = graph;
    return graph;
}

/// @brief キー表示画像の描画幅。高さ基準で縦横比を保つ。無ければ0。
inline int KeyIconDrawWidth(const TuningConfig* tuningConfig, int device,
                            const char* key, int capHeight)
{
    const detail::KeyIconGraph graph =
        KeyIconGraphFor(tuningConfig, device, key);
    if (graph.handle == -1 || tuningConfig == nullptr) {
        return 0;
    }
    const float scale = std::clamp(
        tuningConfig->GetValues().ui.keyIconHeightScale, 0.3f, 3.0f);
    const int drawHeight =
        std::max(1, static_cast<int>(capHeight * scale + 0.5f));
    return std::max(
        1, static_cast<int>(drawHeight *
                                static_cast<float>(graph.width) /
                                static_cast<float>(graph.height) +
                            0.5f));
}

/// @brief キー表示画像を描く。描けたらtrue、未設定ならfalse。
inline bool DrawKeyIcon(const TuningConfig* tuningConfig, int device,
                        const char* key, int x, int y, int capHeight)
{
    const detail::KeyIconGraph graph =
        KeyIconGraphFor(tuningConfig, device, key);
    if (graph.handle == -1 || tuningConfig == nullptr) {
        return false;
    }
    const int drawWidth =
        KeyIconDrawWidth(tuningConfig, device, key, capHeight);
    const float scale = std::clamp(
        tuningConfig->GetValues().ui.keyIconHeightScale, 0.3f, 3.0f);
    const int drawHeight =
        std::max(1, static_cast<int>(capHeight * scale + 0.5f));
    const int drawY = y + (capHeight - drawHeight) / 2;
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 255);
    DrawExtendGraph(x, drawY, x + drawWidth, drawY + drawHeight,
                    graph.handle, TRUE);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    return true;
}


/// @brief リザルト画面の画像を枠いっぱいに切り取って描く。
/// @details 未設定・読込失敗ならfalseを返し、呼び出し側が
///          プレースホルダを描く。縦横比は保ち、はみ出す側を切る。
inline bool DrawResultImage(const TuningConfig* tuningConfig,
                            const char* imageId, int x, int y, int width,
                            int height, int alpha)
{
    if (tuningConfig == nullptr || imageId == nullptr || width <= 0 ||
        height <= 0 || alpha <= 0) {
        return false;
    }
    const auto& paths = tuningConfig->GetValues().ui.resultImagePaths;
    const auto found = paths.find(imageId);
    if (found == paths.end() || found->second.empty()) {
        return false;
    }
    const std::string resolved =
        tuningConfig->ResolveAssetPath(found->second);
    auto& cache = detail::KeyIconCache();
    auto cached = cache.find(resolved);
    if (cached == cache.end()) {
        detail::KeyIconGraph graph;
        graph.handle = LoadGraph(resolved.c_str());
        if (graph.handle != -1) {
            GetGraphSize(graph.handle, &graph.width, &graph.height);
            if (graph.width <= 0 || graph.height <= 0) {
                DeleteGraph(graph.handle);
                graph = {};
            }
        }
        cached = cache.emplace(resolved, graph).first;
    }
    const detail::KeyIconGraph graph = cached->second;
    if (graph.handle == -1) {
        return false;
    }
    // 枠と画像の縦横比を比べ、はみ出す側の中央を切り取る。
    int sourceX = 0;
    int sourceY = 0;
    int sourceWidth = graph.width;
    int sourceHeight = graph.height;
    const float frameRate =
        static_cast<float>(width) / static_cast<float>(height);
    const float imageRate = static_cast<float>(graph.width) /
                            static_cast<float>(graph.height);
    if (imageRate > frameRate) {
        sourceWidth = std::max(
            1, static_cast<int>(graph.height * frameRate + 0.5f));
        sourceX = (graph.width - sourceWidth) / 2;
    } else {
        sourceHeight = std::max(
            1, static_cast<int>(graph.width / frameRate + 0.5f));
        sourceY = (graph.height - sourceHeight) / 2;
    }
    int left = x;
    int top = y;
    int right = x + width;
    int bottom = y + height;
    detail::TransformPoint(left, top);
    detail::TransformPoint(right, bottom);
    detail::SetAlpha(detail::TransformAlpha(alpha));
    DrawRectExtendGraph(left, top, right, bottom, sourceX, sourceY,
                        sourceWidth, sourceHeight, graph.handle, TRUE);
    detail::ResetBlend();
    return true;
}

namespace detail {

/// @brief ランク文字1画分の線分（文字座標系。x -0.5〜0.5、y -0.7〜0.7）。
struct RankStroke {
    float x1;
    float y1;
    float x2;
    float y2;
};

/// @brief ランク文字の画。太い線分の集まりで立体文字を作る。
inline const RankStroke* RankStrokesFor(char rank, int& strokeCount)
{
    static const RankStroke kS[] = {
        {0.34f, 0.52f, -0.16f, 0.64f}, {-0.16f, 0.64f, -0.38f, 0.36f},
        {-0.38f, 0.36f, -0.18f, 0.10f}, {-0.18f, 0.10f, 0.24f, -0.02f},
        {0.24f, -0.02f, 0.38f, -0.30f}, {0.38f, -0.30f, 0.14f, -0.60f},
        {0.14f, -0.60f, -0.34f, -0.52f},
    };
    static const RankStroke kA[] = {
        {-0.42f, -0.64f, -0.04f, 0.66f}, {-0.04f, 0.66f, 0.34f, -0.64f},
        {-0.24f, -0.08f, 0.16f, -0.08f},
    };
    static const RankStroke kB[] = {
        {-0.34f, -0.64f, -0.34f, 0.64f}, {-0.34f, 0.64f, 0.14f, 0.64f},
        {0.14f, 0.64f, 0.34f, 0.38f},   {0.34f, 0.38f, 0.14f, 0.12f},
        {0.14f, 0.12f, -0.34f, 0.12f},  {-0.34f, 0.12f, 0.20f, 0.12f},
        {0.20f, 0.12f, 0.40f, -0.18f},  {0.40f, -0.18f, 0.18f, -0.64f},
        {0.18f, -0.64f, -0.34f, -0.64f},
    };
    static const RankStroke kC[] = {
        {0.36f, 0.48f, 0.02f, 0.66f},   {0.02f, 0.66f, -0.34f, 0.42f},
        {-0.34f, 0.42f, -0.38f, -0.30f}, {-0.38f, -0.30f, -0.02f, -0.62f},
        {-0.02f, -0.62f, 0.36f, -0.48f},
    };
    static const RankStroke kD[] = {
        {-0.34f, -0.64f, -0.34f, 0.64f}, {-0.34f, 0.64f, 0.08f, 0.64f},
        {0.08f, 0.64f, 0.40f, 0.24f},   {0.40f, 0.24f, 0.40f, -0.24f},
        {0.40f, -0.24f, 0.08f, -0.64f}, {0.08f, -0.64f, -0.34f, -0.64f},
    };
    switch (rank) {
    case 'S':
        strokeCount = static_cast<int>(sizeof(kS) / sizeof(kS[0]));
        return kS;
    case 'A':
        strokeCount = static_cast<int>(sizeof(kA) / sizeof(kA[0]));
        return kA;
    case 'B':
        strokeCount = static_cast<int>(sizeof(kB) / sizeof(kB[0]));
        return kB;
    case 'C':
        strokeCount = static_cast<int>(sizeof(kC) / sizeof(kC[0]));
        return kC;
    default:
        strokeCount = static_cast<int>(sizeof(kD) / sizeof(kD[0]));
        return kD;
    }
}

} // namespace detail

/// @brief ランク文字をコード生成の立体文字として描く。
/// @details 太い画を奥へ押し出した形状を投影する。外部モデルは使わない。
/// @param size 文字の高さの目安（ピクセル）。
/// @param rotationY 横回転（ラジアン）。登場時は斜めから正面へ戻す。
/// @param squashY 縦のつぶれ倍率。1で通常、登場時に少しだけ変える。
inline void DrawRankGlyph3D(char rank, int centerX, int centerY, int size,
                            unsigned int frontColor,
                            unsigned int sideColor, int alpha,
                            float rotationY, float squashY)
{
    if (size <= 0 || alpha <= 0) {
        return;
    }
    int strokeCount = 0;
    const detail::RankStroke* strokes =
        detail::RankStrokesFor(rank, strokeCount);
    const float halfStroke = 0.115f;  ///< 画の太さの半分（文字座標系）。
    const float depth = 0.30f;        ///< 押し出しの奥行き。
    const float cosY = std::cos(rotationY);
    const float sinY = std::sin(rotationY);
    const float tiltX = 0.07f; ///< 上から少し見下ろす固定の傾き。
    const float cosX = std::cos(tiltX);
    const float sinX = std::sin(tiltX);

    struct Projected {
        float x;
        float y;
    };
    const auto project = [&](float x, float y, float z) {
        const float rotatedX = x * cosY + z * sinY;
        const float rotatedZ = -x * sinY + z * cosY;
        const float scaledY = y * squashY;
        const float rotatedY = scaledY * cosX - rotatedZ * sinX;
        const float viewZ = scaledY * sinX + rotatedZ * cosX;
        const float perspective = 1.0f / (1.0f + viewZ * 0.22f);
        return Projected{
            static_cast<float>(centerX) +
                rotatedX * static_cast<float>(size) * perspective,
            static_cast<float>(centerY) -
                rotatedY * static_cast<float>(size) * perspective};
    };
    const auto drawQuad = [&](const Projected& a, const Projected& b,
                              const Projected& c, const Projected& d,
                              unsigned int color, int quadAlpha) {
        int ax = static_cast<int>(std::round(a.x));
        int ay = static_cast<int>(std::round(a.y));
        int bx = static_cast<int>(std::round(b.x));
        int by = static_cast<int>(std::round(b.y));
        int cx = static_cast<int>(std::round(c.x));
        int cy = static_cast<int>(std::round(c.y));
        int dx = static_cast<int>(std::round(d.x));
        int dy = static_cast<int>(std::round(d.y));
        detail::TransformPoint(ax, ay);
        detail::TransformPoint(bx, by);
        detail::TransformPoint(cx, cy);
        detail::TransformPoint(dx, dy);
        detail::SetAlpha(detail::TransformAlpha(quadAlpha));
        DrawTriangleAA(static_cast<float>(ax), static_cast<float>(ay),
                       static_cast<float>(bx), static_cast<float>(by),
                       static_cast<float>(cx), static_cast<float>(cy),
                       color, TRUE);
        DrawTriangleAA(static_cast<float>(ax), static_cast<float>(ay),
                       static_cast<float>(cx), static_cast<float>(cy),
                       static_cast<float>(dx), static_cast<float>(dy),
                       color, TRUE);
        detail::ResetBlend();
    };

    // 奥面と側面を先に描き、前面で仕上げる。
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < strokeCount; ++i) {
            const detail::RankStroke& stroke = strokes[i];
            const float dx = stroke.x2 - stroke.x1;
            const float dy = stroke.y2 - stroke.y1;
            const float length = std::sqrt(dx * dx + dy * dy);
            if (length < 0.0001f) {
                continue;
            }
            const float normalX = -dy / length * halfStroke;
            const float normalY = dx / length * halfStroke;
            const float cornerX[4] = {stroke.x1 + normalX,
                                      stroke.x2 + normalX,
                                      stroke.x2 - normalX,
                                      stroke.x1 - normalX};
            const float cornerY[4] = {stroke.y1 + normalY,
                                      stroke.y2 + normalY,
                                      stroke.y2 - normalY,
                                      stroke.y1 - normalY};
            if (pass == 0) {
                // 側面4枚。回転で見える側だけが実質残る。
                for (int edge = 0; edge < 4; ++edge) {
                    const int next = (edge + 1) % 4;
                    drawQuad(project(cornerX[edge], cornerY[edge], 0.0f),
                             project(cornerX[next], cornerY[next], 0.0f),
                             project(cornerX[next], cornerY[next], depth),
                             project(cornerX[edge], cornerY[edge], depth),
                             sideColor, alpha);
                }
            } else {
                drawQuad(project(cornerX[0], cornerY[0], 0.0f),
                         project(cornerX[1], cornerY[1], 0.0f),
                         project(cornerX[2], cornerY[2], 0.0f),
                         project(cornerX[3], cornerY[3], 0.0f),
                         frontColor, alpha);
                // 前面の上側へ細い光を重ね、立体感を出す。
                const float highlight = 0.35f;
                drawQuad(
                    project(cornerX[0], cornerY[0], -0.01f),
                    project(cornerX[1], cornerY[1], -0.01f),
                    project(cornerX[1] + (cornerX[2] - cornerX[1]) *
                                             highlight,
                            cornerY[1] + (cornerY[2] - cornerY[1]) *
                                             highlight,
                            -0.01f),
                    project(cornerX[0] + (cornerX[3] - cornerX[0]) *
                                             highlight,
                            cornerY[0] + (cornerY[3] - cornerY[0]) *
                                             highlight,
                            -0.01f),
                    GetColor(255, 246, 220), alpha * 70 / 255);
            }
        }
    }
}

} // namespace UiDraw
