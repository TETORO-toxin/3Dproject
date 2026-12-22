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
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "DxLib.h"
#include "KeyIconImages.h"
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

/// @brief フォントキャッシュ本体。画面モード変更時の作り直しと共有する。
inline std::array<FontCacheEntry, 48>& FontCache()
{
    static std::array<FontCacheEntry, 48> cache{};
    return cache;
}

/// @brief フォントキャッシュの保持数。
inline size_t& FontCacheCount()
{
    static size_t count = 0;
    return count;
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

    std::array<FontCacheEntry, 48>& cache = FontCache();
    size_t& cacheCount = FontCacheCount();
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

/// @brief 影と縁取りなしで文字を描画する。
/// @details 巨大文字を何度も重ねる演出用。影付き描画は1回で
///          影と本体の2回描くため、重ね描きでは倍の描画量になる。
///          縁は呼び出し側でずらして描く前提で、ここでは省く。
inline void DrawTextPlain(int x, int y, const char* text,
                          unsigned int color, FontRole role, float scale,
                          int alpha = 255)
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
    const int handle = detail::GetFontHandle(
        role, fontScale, detail::ResolveFontFamily(role),
        group.thicknessScale);
    detail::SetAlpha(alpha);
    if (handle == -1) {
        DrawString(x, y, text, color);
    } else {
        DrawStringToHandle(x, y, text, color, handle);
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
        if (text == "左スティック") return "psLeftStick";
        if (text == "右スティック") return "psRightStick";
        if (text == "○／Options") return "psCircleOptions";
        if (text == "○／L3") return "psCircleL3";
        if (text == "○／L3長押し") return "psCircleL3";
        if (text == "○長押し") return "psCircle";
        if (text == "L3長押し") return "psL3";
        if (text == "△／R3") return "psTriangleR3";
        if (text == "Options") return "psOptions";
        if (text == "Create") return "psCreate";
        if (text == "十字キー") return "psDpad";
        if (text == "←→") return "psDpadLeftRight";
        if (text == "タッチパッド") return "psTouchpad";
        return "";
    }
    // キーボード・マウスは併用するため、最後に使ったデバイスが
    // どちらでも、両方のキー表示を画像で描けるようにする。
    if (text == "クリック") return "mouseClick";
    if (text == "タブをクリック") return "mouseTabClick";
    if (text == "右クリック") return "mouseRightClick";
    if (text == "ホバー") return "mouseHover";
    if (text == "ホイール") return "mouseWheel";
    if (text == "マウス") return "mouseMove";
    if (text == "Enter") return "keyEnter";
    if (text == "ESC") return "keyEsc";
    if (text == "↑↓") return "keyArrowsUpDown";
    if (text == "←→") return "keyArrowsLeftRight";
    if (text == "Q／E") return "keyQE";
    if (text == "Space") return "keySpace";
    if (text == "Shift") return "keyShift";
    if (text == "Shift長押し") return "keyShift";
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

/// @brief 画面モード変更後にフォントとキー表示画像を作り直させる。
/// @details フォントハンドルとメモリから作ったキー表示画像は、
///          画面モード変更で復元されないことがある。キャッシュを
///          空にし、次に描くときに現在の画面で作り直す。
inline void InvalidateCaches()
{
    std::array<detail::FontCacheEntry, 48>& fonts = detail::FontCache();
    size_t& fontCount = detail::FontCacheCount();
    for (size_t i = 0; i < fontCount; ++i) {
        if (fonts[i].handle != -1) {
            DeleteFontToHandle(fonts[i].handle);
        }
        fonts[i] = detail::FontCacheEntry{};
    }
    fontCount = 0;
    for (auto& entry : detail::KeyIconCache()) {
        if (entry.second.handle != -1) {
            DeleteGraph(entry.second.handle);
        }
    }
    detail::KeyIconCache().clear();
}

namespace detail {
/// @brief Base64文字列をバイト列へ戻す。不正な文字があれば空を返す。
inline std::vector<std::uint8_t> DecodeBase64(const char* text)
{
    std::vector<std::uint8_t> bytes;
    int accumulator = 0;
    int bitCount = 0;
    for (const char* cursor = text; *cursor != '\0'; ++cursor) {
        const char character = *cursor;
        int value = -1;
        if (character >= 'A' && character <= 'Z') {
            value = character - 'A';
        } else if (character >= 'a' && character <= 'z') {
            value = character - 'a' + 26;
        } else if (character >= '0' && character <= '9') {
            value = character - '0' + 52;
        } else if (character == '+') {
            value = 62;
        } else if (character == '/') {
            value = 63;
        } else if (character == '=') {
            break;
        } else {
            return {};
        }
        accumulator = (accumulator << 6) | value;
        bitCount += 6;
        if (bitCount >= 8) {
            bitCount -= 8;
            bytes.push_back(static_cast<std::uint8_t>(
                (accumulator >> bitCount) & 0xFF));
        }
    }
    return bytes;
}

/// @brief 設定パスが初期同梱のキー表示画像を指すか。
/// @details エディタで付け替えた別画像の読込失敗まで埋め込みで
///          隠さないよう、初期パス
///          （assets/ui/key_icons/<ID>.png）のときだけ真にする。
inline bool IsBundledKeyIconPath(const std::string& path,
                                 const char* iconId)
{
    const std::string suffix =
        std::string("key_icons/") + iconId + ".png";
    const std::string windowsSuffix =
        std::string("key_icons\\") + iconId + ".png";
    const auto endsWith = [&path](const std::string& tail) {
        return path.size() >= tail.size() &&
               path.compare(path.size() - tail.size(), tail.size(),
                            tail) == 0;
    };
    return endsWith(suffix) || endsWith(windowsSuffix);
}

/// @brief 埋め込みキー表示画像を読み込む。無ければhandle=-1。
inline KeyIconGraph LoadEmbeddedKeyIcon(const char* iconId)
{
    for (const auto& icon : KeyIconImages::kIcons) {
        if (std::string(icon.id) != iconId) {
            continue;
        }
        const std::vector<std::uint8_t> png =
            DecodeBase64(icon.pngBase64);
        if (png.empty() ||
            static_cast<int>(png.size()) != icon.pngByteCount) {
            return {};
        }
        KeyIconGraph graph;
        graph.handle =
            CreateGraphFromMem(png.data(), static_cast<int>(png.size()));
        if (graph.handle != -1) {
            graph.width = icon.width;
            graph.height = icon.height;
        }
        return graph;
    }
    return {};
}
} // namespace detail

/// @brief 設定されたキー表示画像を返す。未設定・読込失敗ならhandle=-1。
/// @details 初期同梱パスで画像ファイルが無い場合は、埋め込み画像を
///          使う。エディタで付け替えた画像や、外した（空の）設定は
///          従来どおりファイル読込と文字表示に従う。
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
    if (graph.handle == -1 &&
        detail::IsBundledKeyIconPath(found->second, iconId)) {
        graph = detail::LoadEmbeddedKeyIcon(iconId);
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
///          プレースホルダを描く。縦横比は保ち、表示位置と拡大率に
///          従ってはみ出す側を切る。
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
    // 枠と画像の縦横比を比べ、はみ出す側を切り取る。切り取る中心は
    // エディタの表示位置で決め、既定は顔や上半身が写るよう上寄せにする。
    ResultImageFraming framing;
    const auto& framingMap =
        tuningConfig->GetValues().ui.resultImageFraming;
    if (const auto foundFraming = framingMap.find(imageId);
        foundFraming != framingMap.end()) {
        framing = foundFraming->second;
    }
    const float offsetX = std::clamp(framing.offsetX, -1.0f, 1.0f);
    const float offsetY = std::clamp(framing.offsetY, -1.0f, 1.0f);
    const float zoom = std::clamp(framing.scale, 0.25f, 4.0f);
    const float frameRate =
        static_cast<float>(width) / static_cast<float>(height);
    const float imageRate = static_cast<float>(graph.width) /
                            static_cast<float>(graph.height);
    float cropWidth = static_cast<float>(graph.width);
    float cropHeight = static_cast<float>(graph.height);
    if (imageRate > frameRate) {
        cropWidth = graph.height * frameRate;
    } else {
        cropHeight = graph.width / frameRate;
    }
    cropWidth /= zoom;
    cropHeight /= zoom;
    // 拡大率が1未満で切り取り範囲が画像を超える場合は、その側は
    // 画像全体を使い、描画先を縮めて余った側に枠の背景が見える
    // ようにする（全体が入る）。
    const int sourceWidth = std::clamp(
        static_cast<int>(cropWidth + 0.5f), 1, graph.width);
    const int sourceHeight = std::clamp(
        static_cast<int>(cropHeight + 0.5f), 1, graph.height);
    const float centerX = (0.5f + 0.5f * offsetX) * graph.width;
    const float centerY = (0.5f + 0.5f * offsetY) * graph.height;
    const int sourceX = std::clamp(
        static_cast<int>(centerX - sourceWidth * 0.5f + 0.5f), 0,
        graph.width - sourceWidth);
    const int sourceY = std::clamp(
        static_cast<int>(centerY - sourceHeight * 0.5f + 0.5f), 0,
        graph.height - sourceHeight);
    const int drawWidth = std::clamp(
        static_cast<int>(sourceWidth * width / cropWidth + 0.5f), 1,
        width);
    const int drawHeight = std::clamp(
        static_cast<int>(sourceHeight * height / cropHeight + 0.5f), 1,
        height);
    int left = x + (width - drawWidth) / 2;
    int top = y + (height - drawHeight) / 2;
    int right = left + drawWidth;
    int bottom = top + drawHeight;
    detail::TransformPoint(left, top);
    detail::TransformPoint(right, bottom);
    detail::SetAlpha(detail::TransformAlpha(alpha));
    DrawRectExtendGraph(left, top, right, bottom, sourceX, sourceY,
                        sourceWidth, sourceHeight, graph.handle, TRUE);
    detail::ResetBlend();
    return true;
}

namespace detail {

/// @brief ランク文字の輪郭点（文字座標系。x -0.5〜0.5、y -0.7〜0.7）。
struct RankPoint {
    float x;
    float y;
};

/// @brief 輪郭を押し出したランク文字の形状。初回だけ生成して使い回す。
struct RankGlyphShape {
    std::vector<RankPoint> points;      ///< 輪郭点（外形と穴を連結）。
    std::vector<RankPoint> bevelPoints; ///< 前面側へ寄せた面取り用の輪郭点。
    std::vector<std::array<int, 2>> contours; ///< 輪郭ごとの開始位置と点数。
    std::vector<std::array<int, 3>> triangles; ///< 前面・背面の三角形分割。
};

inline RankPoint RankSub(const RankPoint& a, const RankPoint& b)
{
    return RankPoint{a.x - b.x, a.y - b.y};
}

inline float RankCross(const RankPoint& a, const RankPoint& b)
{
    return a.x * b.y - a.y * b.x;
}

inline float RankLength(const RankPoint& a)
{
    return std::sqrt(a.x * a.x + a.y * a.y);
}

/// @brief 3次ベジェ曲線を輪郭へ追加する。始点は既存の末尾と重なるため省く。
inline void AppendRankCubic(std::vector<RankPoint>& contour,
                            const RankPoint& p0, const RankPoint& p1,
                            const RankPoint& p2, const RankPoint& p3,
                            int segments)
{
    for (int i = 0; i <= segments; ++i) {
        if (i == 0 && !contour.empty()) {
            continue;
        }
        const float t = static_cast<float>(i) / static_cast<float>(segments);
        const float u = 1.0f - t;
        contour.push_back(RankPoint{
            u * u * u * p0.x + 3.0f * u * u * t * p1.x +
                3.0f * u * t * t * p2.x + t * t * t * p3.x,
            u * u * u * p0.y + 3.0f * u * u * t * p1.y +
                3.0f * u * t * t * p2.y + t * t * t * p3.y});
    }
}

/// @brief 楕円弧を輪郭へ追加する。角度は度で、始点の重なりは省く。
inline void AppendRankArc(std::vector<RankPoint>& contour, float centerX,
                          float centerY, float radiusX, float radiusY,
                          float startDegrees, float endDegrees, int segments)
{
    const float kPi = 3.14159265f;
    for (int i = 0; i <= segments; ++i) {
        if (i == 0 && !contour.empty()) {
            continue;
        }
        const float degrees = startDegrees + (endDegrees - startDegrees) *
                                                 static_cast<float>(i) /
                                                 static_cast<float>(segments);
        const float radians = degrees * kPi / 180.0f;
        contour.push_back(
            RankPoint{centerX + radiusX * std::cos(radians),
                      centerY + radiusY * std::sin(radians)});
    }
}

/// @brief 中心線の両側へ幅を持たせた輪郭を作る。SとCの曲線用。
/// @details 中心線はベジェで滑らかにし、法線方向へずらすため、
///          矩形の組み合わせにはならず曲線のまま押し出せる。
inline std::vector<RankPoint> RankRibbonOutline(
    const std::vector<RankPoint>& centerLine, float halfWidth)
{
    std::vector<RankPoint> outline;
    const int count = static_cast<int>(centerLine.size());
    outline.reserve(static_cast<std::size_t>(count) * 2);
    for (int side = 0; side < 2; ++side) {
        for (int step = 0; step < count; ++step) {
            const int index = side == 0 ? step : count - 1 - step;
            const RankPoint& point = centerLine[static_cast<std::size_t>(index)];
            const RankPoint& before =
                centerLine[static_cast<std::size_t>(std::max(0, index - 1))];
            const RankPoint& after = centerLine[static_cast<std::size_t>(
                std::min(count - 1, index + 1))];
            RankPoint tangent = RankSub(after, before);
            const float length = RankLength(tangent);
            if (length < 0.0001f) {
                tangent = RankPoint{1.0f, 0.0f};
            } else {
                tangent.x /= length;
                tangent.y /= length;
            }
            const float sign = side == 0 ? 1.0f : -1.0f;
            outline.push_back(RankPoint{
                point.x - tangent.y * halfWidth * sign,
                point.y + tangent.x * halfWidth * sign});
        }
    }
    return outline;
}

inline float RankSignedArea(const std::vector<RankPoint>& contour)
{
    float area = 0.0f;
    const int count = static_cast<int>(contour.size());
    for (int i = 0; i < count; ++i) {
        const RankPoint& a = contour[static_cast<std::size_t>(i)];
        const RankPoint& b =
            contour[static_cast<std::size_t>((i + 1) % count)];
        area += a.x * b.y - b.x * a.y;
    }
    return area * 0.5f;
}

inline bool RankPointInPolygon(const RankPoint& point,
                               const std::vector<RankPoint>& contour)
{
    bool inside = false;
    const int count = static_cast<int>(contour.size());
    for (int i = 0, j = count - 1; i < count; j = i++) {
        const RankPoint& a = contour[static_cast<std::size_t>(i)];
        const RankPoint& b = contour[static_cast<std::size_t>(j)];
        if ((a.y > point.y) != (b.y > point.y)) {
            const float crossX =
                a.x + (point.y - a.y) / (b.y - a.y) * (b.x - a.x);
            if (point.x < crossX) {
                inside = !inside;
            }
        }
    }
    return inside;
}

/// @brief 線分同士が端点以外で交わるか。穴をつなぐ橋の可否判定用。
inline bool RankSegmentsCross(const RankPoint& a, const RankPoint& b,
                              const RankPoint& c, const RankPoint& d)
{
    const float eps = 0.00001f;
    const auto coincident = [eps](const RankPoint& p, const RankPoint& q) {
        return std::abs(p.x - q.x) < eps && std::abs(p.y - q.y) < eps;
    };
    if (coincident(a, c) || coincident(a, d) || coincident(b, c) ||
        coincident(b, d)) {
        return false;
    }
    const float cross1 = RankCross(RankSub(b, a), RankSub(c, a));
    const float cross2 = RankCross(RankSub(b, a), RankSub(d, a));
    const float cross3 = RankCross(RankSub(d, c), RankSub(a, c));
    const float cross4 = RankCross(RankSub(d, c), RankSub(b, c));
    return ((cross1 > eps && cross2 < -eps) ||
            (cross1 < -eps && cross2 > eps)) &&
           ((cross3 > eps && cross4 < -eps) ||
            (cross3 < -eps && cross4 > eps));
}

/// @brief 輪郭（外形＋穴）を三角形分割する。生成は初回だけ。
inline std::vector<std::array<int, 3>> TriangulateRankGlyph(
    const std::vector<std::vector<RankPoint>>& contours,
    const std::vector<int>& contourStarts)
{
    // 穴は橋で外形へつなぎ、1つの多角形にしてから耳切りする。
    std::vector<int> polygon;
    const int outerCount = static_cast<int>(contours[0].size());
    for (int i = 0; i < outerCount; ++i) {
        polygon.push_back(contourStarts[0] + i);
    }
    const auto pointAt = [&](int globalIndex) {
        int contourIndex = 0;
        while (contourIndex + 1 < static_cast<int>(contours.size()) &&
               globalIndex >= contourStarts[static_cast<std::size_t>(
                                  contourIndex + 1)]) {
            ++contourIndex;
        }
        return contours[static_cast<std::size_t>(contourIndex)]
                       [static_cast<std::size_t>(
                           globalIndex -
                           contourStarts[static_cast<std::size_t>(
                               contourIndex)])];
    };
    for (std::size_t hole = 1; hole < contours.size(); ++hole) {
        const std::vector<RankPoint>& holeContour = contours[hole];
        int holeStart = 0;
        for (int i = 1; i < static_cast<int>(holeContour.size()); ++i) {
            if (holeContour[static_cast<std::size_t>(i)].x >
                holeContour[static_cast<std::size_t>(holeStart)].x) {
                holeStart = i;
            }
        }
        const RankPoint holePoint =
            holeContour[static_cast<std::size_t>(holeStart)];
        // 橋の相手は、どの輪郭とも交わらず中点が素材の中にある最寄りの点。
        std::vector<int> candidates = polygon;
        std::sort(candidates.begin(), candidates.end(),
                  [&](int a, int b) {
                      const RankPoint pa = pointAt(a);
                      const RankPoint pb = pointAt(b);
                      const float da = (pa.x - holePoint.x) *
                                           (pa.x - holePoint.x) +
                                       (pa.y - holePoint.y) *
                                           (pa.y - holePoint.y);
                      const float db = (pb.x - holePoint.x) *
                                           (pb.x - holePoint.x) +
                                       (pb.y - holePoint.y) *
                                           (pb.y - holePoint.y);
                      return da < db;
                  });
        int bridgePosition = -1;
        for (int candidate : candidates) {
            const RankPoint candidatePoint = pointAt(candidate);
            bool crosses = false;
            for (const std::vector<RankPoint>& contour : contours) {
                const int count = static_cast<int>(contour.size());
                for (int i = 0; i < count && !crosses; ++i) {
                    crosses = RankSegmentsCross(
                        holePoint, candidatePoint,
                        contour[static_cast<std::size_t>(i)],
                        contour[static_cast<std::size_t>((i + 1) % count)]);
                }
                if (crosses) {
                    break;
                }
            }
            const RankPoint middle{(holePoint.x + candidatePoint.x) * 0.5f,
                                   (holePoint.y + candidatePoint.y) * 0.5f};
            if (crosses || !RankPointInPolygon(middle, contours[0])) {
                continue;
            }
            bool middleInHole = false;
            for (std::size_t other = 1; other < contours.size(); ++other) {
                middleInHole =
                    middleInHole || RankPointInPolygon(middle, contours[other]);
            }
            if (middleInHole) {
                continue;
            }
            for (int i = 0; i < static_cast<int>(polygon.size()); ++i) {
                if (polygon[static_cast<std::size_t>(i)] == candidate) {
                    bridgePosition = i;
                    break;
                }
            }
            if (bridgePosition >= 0) {
                break;
            }
        }
        if (bridgePosition < 0) {
            continue;
        }
        std::vector<int> merged;
        merged.insert(merged.end(), polygon.begin(),
                      polygon.begin() + bridgePosition + 1);
        const int holeCount = static_cast<int>(holeContour.size());
        for (int step = 0; step <= holeCount; ++step) {
            merged.push_back(contourStarts[hole] +
                             (holeStart + step) % holeCount);
        }
        merged.push_back(polygon[static_cast<std::size_t>(bridgePosition)]);
        merged.insert(merged.end(), polygon.begin() + bridgePosition + 1,
                      polygon.end());
        polygon = merged;
    }

    std::vector<std::array<int, 3>> triangles;
    const float eps = 0.0000001f;
    int guard = 0;
    while (polygon.size() > 3 && guard < 100000) {
        ++guard;
        bool clipped = false;
        const int count = static_cast<int>(polygon.size());
        for (int i = 0; i < count; ++i) {
            const int prevIndex = polygon[static_cast<std::size_t>(
                (i + count - 1) % count)];
            const int currentIndex = polygon[static_cast<std::size_t>(i)];
            const int nextIndex =
                polygon[static_cast<std::size_t>((i + 1) % count)];
            const RankPoint a = pointAt(prevIndex);
            const RankPoint b = pointAt(currentIndex);
            const RankPoint c = pointAt(nextIndex);
            if (RankCross(RankSub(b, a), RankSub(c, a)) <= eps) {
                continue;
            }
            bool contains = false;
            for (int j = 0; j < count && !contains; ++j) {
                const RankPoint p =
                    pointAt(polygon[static_cast<std::size_t>(j)]);
                const auto coincident = [eps](const RankPoint& u,
                                              const RankPoint& v) {
                    return std::abs(u.x - v.x) < 0.00001f &&
                           std::abs(u.y - v.y) < 0.00001f;
                };
                if (coincident(p, a) || coincident(p, b) ||
                    coincident(p, c)) {
                    continue;
                }
                const float cross1 = RankCross(RankSub(b, a), RankSub(p, a));
                const float cross2 = RankCross(RankSub(c, b), RankSub(p, b));
                const float cross3 = RankCross(RankSub(a, c), RankSub(p, c));
                contains = cross1 > eps && cross2 > eps && cross3 > eps;
            }
            if (contains) {
                continue;
            }
            triangles.push_back(
                std::array<int, 3>{prevIndex, currentIndex, nextIndex});
            polygon.erase(polygon.begin() + i);
            clipped = true;
            break;
        }
        if (!clipped) {
            break;
        }
    }
    if (polygon.size() == 3) {
        triangles.push_back(
            std::array<int, 3>{polygon[0], polygon[1], polygon[2]});
    } else if (polygon.size() > 3) {
        // 念のための扇形分割。形が崩れるより表示を優先する。
        for (std::size_t i = 1; i + 1 < polygon.size(); ++i) {
            triangles.push_back(
                std::array<int, 3>{polygon[0], polygon[i], polygon[i + 1]});
        }
    }
    return triangles;
}

/// @brief ランク1文字分の輪郭を定義し、面取り点と三角形分割まで作る。
inline RankGlyphShape BuildRankGlyphShape(char rank)
{
    std::vector<std::vector<RankPoint>> contours;
    if (rank == 'S' || rank == 'C') {
        std::vector<RankPoint> centerLine;
        if (rank == 'S') {
            AppendRankCubic(centerLine, RankPoint{0.28f, 0.44f},
                            RankPoint{0.17f, 0.60f}, RankPoint{-0.02f, 0.64f},
                            RankPoint{-0.20f, 0.55f}, 12);
            AppendRankCubic(centerLine, RankPoint{-0.20f, 0.55f},
                            RankPoint{-0.36f, 0.46f}, RankPoint{-0.36f, 0.30f},
                            RankPoint{-0.22f, 0.20f}, 12);
            AppendRankCubic(centerLine, RankPoint{-0.22f, 0.20f},
                            RankPoint{-0.08f, 0.10f}, RankPoint{0.10f, 0.06f},
                            RankPoint{0.22f, -0.04f}, 12);
            AppendRankCubic(centerLine, RankPoint{0.22f, -0.04f},
                            RankPoint{0.36f, -0.16f}, RankPoint{0.34f, -0.38f},
                            RankPoint{0.18f, -0.50f}, 12);
            AppendRankCubic(centerLine, RankPoint{0.18f, -0.50f},
                            RankPoint{0.02f, -0.62f}, RankPoint{-0.18f, -0.62f},
                            RankPoint{-0.28f, -0.50f}, 12);
        } else {
            AppendRankCubic(centerLine, RankPoint{0.32f, 0.44f},
                            RankPoint{0.16f, 0.62f}, RankPoint{-0.08f, 0.66f},
                            RankPoint{-0.26f, 0.50f}, 16);
            AppendRankCubic(centerLine, RankPoint{-0.26f, 0.50f},
                            RankPoint{-0.42f, 0.34f}, RankPoint{-0.42f, -0.34f},
                            RankPoint{-0.26f, -0.50f}, 16);
            AppendRankCubic(centerLine, RankPoint{-0.26f, -0.50f},
                            RankPoint{-0.08f, -0.66f}, RankPoint{0.16f, -0.62f},
                            RankPoint{0.32f, -0.44f}, 16);
        }
        // 他のランクと高さ・幅をそろえる。
        for (RankPoint& point : centerLine) {
            point.x *= 0.96f;
            point.y *= 0.93f;
        }
        contours.push_back(RankRibbonOutline(centerLine, 0.115f));
    } else if (rank == 'A') {
        contours.push_back(std::vector<RankPoint>{
            {-0.44f, -0.66f}, {-0.10f, 0.60f}, {-0.04f, 0.66f},
            {0.04f, 0.66f},   {0.10f, 0.60f},  {0.44f, -0.66f},
            {0.22f, -0.66f},  {0.16f, -0.34f}, {-0.16f, -0.34f},
            {-0.22f, -0.66f}});
        contours.push_back(std::vector<RankPoint>{
            {-0.10f, -0.12f}, {0.0f, 0.30f}, {0.10f, -0.12f}});
    } else if (rank == 'B') {
        std::vector<RankPoint> outer{{-0.36f, -0.66f},
                                     {-0.36f, 0.66f},
                                     {0.06f, 0.66f}};
        AppendRankCubic(outer, RankPoint{0.06f, 0.66f},
                        RankPoint{0.34f, 0.66f}, RankPoint{0.40f, 0.44f},
                        RankPoint{0.34f, 0.26f}, 12);
        AppendRankCubic(outer, RankPoint{0.34f, 0.26f},
                        RankPoint{0.30f, 0.14f}, RankPoint{0.24f, 0.10f},
                        RankPoint{0.16f, 0.08f}, 8);
        AppendRankCubic(outer, RankPoint{0.16f, 0.08f},
                        RankPoint{0.36f, 0.04f}, RankPoint{0.44f, -0.16f},
                        RankPoint{0.40f, -0.38f}, 12);
        AppendRankCubic(outer, RankPoint{0.40f, -0.38f},
                        RankPoint{0.36f, -0.58f}, RankPoint{0.24f, -0.66f},
                        RankPoint{0.06f, -0.66f}, 12);
        contours.push_back(outer);
        std::vector<RankPoint> upperHole{{-0.13f, 0.18f},
                                         {-0.13f, 0.44f},
                                         {0.04f, 0.44f}};
        AppendRankCubic(upperHole, RankPoint{0.04f, 0.44f},
                        RankPoint{0.17f, 0.44f}, RankPoint{0.17f, 0.18f},
                        RankPoint{0.04f, 0.18f}, 12);
        contours.push_back(upperHole);
        std::vector<RankPoint> lowerHole{{-0.13f, -0.44f},
                                         {-0.13f, -0.08f},
                                         {0.06f, -0.08f}};
        AppendRankCubic(lowerHole, RankPoint{0.06f, -0.08f},
                        RankPoint{0.21f, -0.08f}, RankPoint{0.21f, -0.44f},
                        RankPoint{0.06f, -0.44f}, 12);
        contours.push_back(lowerHole);
    } else {
        std::vector<RankPoint> outer{{-0.36f, -0.66f},
                                     {-0.36f, 0.66f},
                                     {0.02f, 0.66f}};
        AppendRankArc(outer, 0.02f, 0.0f, 0.42f, 0.66f, 90.0f, -90.0f, 28);
        contours.push_back(outer);
        std::vector<RankPoint> hole{{-0.13f, -0.44f},
                                    {-0.13f, 0.44f},
                                    {0.0f, 0.44f}};
        AppendRankArc(hole, 0.0f, 0.0f, 0.20f, 0.44f, 90.0f, -90.0f, 24);
        contours.push_back(hole);
    }

    // 外形は反時計回り、穴は時計回りにそろえる（y上向きの座標系）。
    for (std::size_t i = 0; i < contours.size(); ++i) {
        const float area = RankSignedArea(contours[i]);
        if ((i == 0 && area < 0.0f) || (i > 0 && area > 0.0f)) {
            std::reverse(contours[i].begin(), contours[i].end());
        }
    }

    RankGlyphShape shape;
    std::vector<int> contourStarts;
    for (const std::vector<RankPoint>& contour : contours) {
        contourStarts.push_back(static_cast<int>(shape.points.size()));
        shape.contours.push_back(std::array<int, 2>{
            static_cast<int>(shape.points.size()),
            static_cast<int>(contour.size())});
        shape.points.insert(shape.points.end(), contour.begin(),
                            contour.end());
    }
    shape.triangles = TriangulateRankGlyph(contours, contourStarts);

    // 面取り点は輪郭を素材の内側へ少し寄せたもの。前面はこの形で描く。
    const float bevel = 0.028f;
    shape.bevelPoints = shape.points;
    for (const std::array<int, 2>& range : shape.contours) {
        const int start = range[0];
        const int count = range[1];
        for (int i = 0; i < count; ++i) {
            const RankPoint& point =
                shape.points[static_cast<std::size_t>(start + i)];
            const RankPoint& before = shape.points[static_cast<std::size_t>(
                start + (i + count - 1) % count)];
            const RankPoint& after = shape.points[static_cast<std::size_t>(
                start + (i + 1) % count)];
            const auto inwardNormal = [](const RankPoint& from,
                                         const RankPoint& to) {
                RankPoint edge = RankSub(to, from);
                const float length = RankLength(edge);
                if (length < 0.0001f) {
                    return RankPoint{0.0f, 0.0f};
                }
                // 外形（反時計回り）でも穴（時計回り）でも素材側は左。
                return RankPoint{-edge.y / length, edge.x / length};
            };
            RankPoint bisector{inwardNormal(before, point).x +
                                   inwardNormal(point, after).x,
                               inwardNormal(before, point).y +
                                   inwardNormal(point, after).y};
            const float length = RankLength(bisector);
            if (length < 0.0001f) {
                continue;
            }
            const float offset =
                std::min(bevel * 1.8f, bevel / std::max(0.55f, length * 0.5f));
            shape.bevelPoints[static_cast<std::size_t>(start + i)] =
                RankPoint{point.x + bisector.x / length * offset,
                          point.y + bisector.y / length * offset};
        }
    }
    return shape;
}

/// @brief ランク文字の形状を返す。5文字分を初回に生成して保持する。
inline const RankGlyphShape& RankGlyphShapeFor(char rank)
{
    static const std::array<RankGlyphShape, 5> shapes = {
        BuildRankGlyphShape('S'), BuildRankGlyphShape('A'),
        BuildRankGlyphShape('B'), BuildRankGlyphShape('C'),
        BuildRankGlyphShape('D')};
    switch (rank) {
    case 'S':
        return shapes[0];
    case 'A':
        return shapes[1];
    case 'B':
        return shapes[2];
    case 'C':
        return shapes[3];
    default:
        return shapes[4];
    }
}

/// @brief 色を明暗へ寄せる。色コードの並びは既存の取り出し方に合わせる。
inline unsigned int ScaleRankColor(unsigned int color, float rate)
{
    const auto channel = [rate](unsigned int value) {
        return std::clamp(
            static_cast<int>(static_cast<float>(value) * rate + 0.5f), 0,
            255);
    };
    return GetColor(channel((color >> 16) & 0xFFu),
                    channel((color >> 8) & 0xFFu), channel(color & 0xFFu));
}

inline unsigned int MixRankColor(unsigned int from, unsigned int to,
                                 float rate)
{
    const auto channel = [rate](unsigned int a, unsigned int b) {
        return std::clamp(
            static_cast<int>(static_cast<float>(a) +
                                 (static_cast<float>(b) -
                                  static_cast<float>(a)) *
                                     rate +
                             0.5f),
            0, 255);
    };
    return GetColor(
        channel((from >> 16) & 0xFFu, (to >> 16) & 0xFFu),
        channel((from >> 8) & 0xFFu, (to >> 8) & 0xFFu),
        channel(from & 0xFFu, to & 0xFFu));
}

} // namespace detail

/// @brief ランク文字を滑らかな輪郭の立体文字として描く。
/// @details 文字の輪郭（SとCはベジェ中心線のオフセット、他は穴付き輪郭）を
///          奥へ押し出し、面取りと陰影で立体感を出す。外部モデルは使わない。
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
    const detail::RankGlyphShape& shape = detail::RankGlyphShapeFor(rank);
    const float depth = 0.26f;      ///< 押し出しの奥行き。
    const float bevelDepth = 0.06f; ///< 面取りが前面へ出る量。
    const float cosY = std::cos(rotationY);
    const float sinY = std::sin(rotationY);
    const float tiltX = 0.07f; ///< 固定の傾き。
    const float cosX = std::cos(tiltX);
    const float sinX = std::sin(tiltX);

    // 要素変換は1回だけ読み、点ごとに読み直さない。
    const bool transformActive = detail::IsTransformActive();
    const detail::ElementState element = detail::CurrentElement();
    const float layoutScale =
        transformActive ? GetLayout().scale : 1.0f;

    struct Projected {
        float x;
        float y;
    };
    const auto project = [&](float x, float y, float z) {
        const float shearedX = x + y * 0.07f; // わずかな斜体。
        const float rotatedX = shearedX * cosY + z * sinY;
        const float rotatedZ = -shearedX * sinY + z * cosY;
        const float scaledY = y * squashY;
        const float rotatedY = scaledY * cosX - rotatedZ * sinX;
        const float viewZ = scaledY * sinX + rotatedZ * cosX;
        const float perspective = 1.0f / (1.0f + viewZ * 0.22f);
        float screenX = static_cast<float>(centerX) +
                        rotatedX * static_cast<float>(size) * perspective;
        float screenY = static_cast<float>(centerY) -
                        rotatedY * static_cast<float>(size) * perspective;
        if (transformActive) {
            screenX = element.anchorX + element.offsetX * layoutScale +
                      (screenX - element.anchorX) * element.scale;
            screenY = element.anchorY + element.offsetY * layoutScale +
                      (screenY - element.anchorY) * element.scale;
        }
        return Projected{screenX, screenY};
    };
    const auto drawTriangle = [](Projected a, Projected b, Projected c,
                                 unsigned int color) {
        // 隣り合う三角形の継ぎ目が透けないよう、重心から少し広げる。
        const float centroidX = (a.x + b.x + c.x) / 3.0f;
        const float centroidY = (a.y + b.y + c.y) / 3.0f;
        const auto expand = [&](Projected point) {
            const float dx = point.x - centroidX;
            const float dy = point.y - centroidY;
            const float length = std::sqrt(dx * dx + dy * dy);
            if (length < 0.001f) {
                return point;
            }
            return Projected{point.x + dx / length * 0.6f,
                             point.y + dy / length * 0.6f};
        };
        a = expand(a);
        b = expand(b);
        c = expand(c);
        DrawTriangleAA(a.x, a.y, b.x, b.y, c.x, c.y, color, TRUE);
    };
    const auto drawQuad = [&](const Projected& a, const Projected& b,
                              const Projected& c, const Projected& d,
                              unsigned int color) {
        drawTriangle(a, b, c, color);
        drawTriangle(a, c, d, color);
    };

    detail::SetAlpha(detail::TransformAlpha(alpha));

    // 背面、側面、面取り、前面の順に描く。
    const unsigned int backColor = detail::ScaleRankColor(sideColor, 0.5f);
    for (const std::array<int, 3>& triangle : shape.triangles) {
        Projected projected[3];
        for (int i = 0; i < 3; ++i) {
            const detail::RankPoint& point =
                shape.points[static_cast<std::size_t>(triangle[i])];
            projected[i] = project(point.x, point.y, depth);
        }
        drawTriangle(projected[0], projected[1], projected[2], backColor);
    }

    // 光は左上・手前から。側面と面取りの明暗に使う。
    const auto lightRate = [](float normalX, float normalY, float normalZ) {
        return (-0.45f * normalX + 0.70f * normalY - 0.55f * normalZ) /
               1.0f;
    };
    // 側面をすべて描いてから面取りを描く。混ぜると後の側面が
    // 先の面取りへ重なって、曲線部に暗い欠けが出る。
    for (int pass = 0; pass < 2; ++pass) {
        for (const std::array<int, 2>& range : shape.contours) {
            const int start = range[0];
            const int count = range[1];
            for (int i = 0; i < count; ++i) {
                const int current = start + i;
                const int next = start + (i + 1) % count;
                const detail::RankPoint& a =
                    shape.points[static_cast<std::size_t>(current)];
                const detail::RankPoint& b =
                    shape.points[static_cast<std::size_t>(next)];
                detail::RankPoint edge = detail::RankSub(b, a);
                const float length = detail::RankLength(edge);
                if (length < 0.0001f) {
                    continue;
                }
                edge.x /= length;
                edge.y /= length;
                // 外向き法線は外形でも穴でも辺の右側。
                const float normalX = edge.y;
                const float normalY = -edge.x;
                const float rotatedNormalZ =
                    normalY * sinX - normalX * sinY * cosX;
                if (pass == 0 && rotatedNormalZ < 0.02f) {
                    const float brightness =
                        0.55f + 0.55f * std::max(0.0f, lightRate(normalX, normalY,
                                                                 0.0f));
                    drawQuad(project(a.x, a.y, 0.0f), project(b.x, b.y, 0.0f),
                             project(b.x, b.y, depth), project(a.x, a.y, depth),
                             detail::ScaleRankColor(sideColor, brightness));
                }
                if (pass == 0) {
                    continue;
                }
                const detail::RankPoint& bevelA =
                    shape.bevelPoints[static_cast<std::size_t>(current)];
                const detail::RankPoint& bevelB =
                    shape.bevelPoints[static_cast<std::size_t>(next)];
                const float bevelBrightness = std::clamp(
                    0.78f + 0.45f * lightRate(normalX, normalY, -0.8f), 0.55f,
                    1.20f);
                drawQuad(project(a.x, a.y, 0.0f), project(b.x, b.y, 0.0f),
                         project(bevelB.x, bevelB.y, -bevelDepth),
                         project(bevelA.x, bevelA.y, -bevelDepth),
                         detail::ScaleRankColor(frontColor, bevelBrightness));
            }
        }
    }

    // 前面は上下のグラデーション。大きな三角形だけ分けて色の段を細かくする。
    struct FrontPiece {
        detail::RankPoint a;
        detail::RankPoint b;
        detail::RankPoint c;
        int depthLevel;
    };
    std::vector<FrontPiece> pieces;
    for (const std::array<int, 3>& triangle : shape.triangles) {
        pieces.push_back(FrontPiece{
            shape.bevelPoints[static_cast<std::size_t>(triangle[0])],
            shape.bevelPoints[static_cast<std::size_t>(triangle[1])],
            shape.bevelPoints[static_cast<std::size_t>(triangle[2])], 0});
    }
    while (!pieces.empty()) {
        const FrontPiece piece = pieces.back();
        pieces.pop_back();
        const float longest = std::max(
            detail::RankLength(detail::RankSub(piece.b, piece.a)),
            std::max(detail::RankLength(detail::RankSub(piece.c, piece.b)),
                     detail::RankLength(detail::RankSub(piece.a, piece.c))));
        if (longest > 0.40f && piece.depthLevel < 2) {
            const auto midpoint = [](const detail::RankPoint& p,
                                     const detail::RankPoint& q) {
                return detail::RankPoint{(p.x + q.x) * 0.5f,
                                         (p.y + q.y) * 0.5f};
            };
            const detail::RankPoint ab = midpoint(piece.a, piece.b);
            const detail::RankPoint bc = midpoint(piece.b, piece.c);
            const detail::RankPoint ca = midpoint(piece.c, piece.a);
            const int nextLevel = piece.depthLevel + 1;
            pieces.push_back(FrontPiece{piece.a, ab, ca, nextLevel});
            pieces.push_back(FrontPiece{ab, piece.b, bc, nextLevel});
            pieces.push_back(FrontPiece{ca, bc, piece.c, nextLevel});
            pieces.push_back(FrontPiece{ab, bc, ca, nextLevel});
            continue;
        }
        const float centroidY = (piece.a.y + piece.b.y + piece.c.y) / 3.0f;
        const float rate =
            std::clamp((centroidY + 0.66f) / 1.32f, 0.0f, 1.0f);
        unsigned int color = frontColor;
        if (rate > 0.55f) {
            color = detail::MixRankColor(frontColor, GetColor(255, 246, 220),
                                         (rate - 0.55f) / 0.45f * 0.22f);
        } else {
            color = detail::ScaleRankColor(frontColor,
                                           0.88f + 0.12f * rate / 0.55f);
        }
        drawTriangle(project(piece.a.x, piece.a.y, -bevelDepth),
                     project(piece.b.x, piece.b.y, -bevelDepth),
                     project(piece.c.x, piece.c.y, -bevelDepth), color);
    }

    detail::ResetBlend();
}
} // namespace UiDraw
