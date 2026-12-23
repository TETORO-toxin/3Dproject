/// @file PlayerDraw.cpp
/// @brief プレイヤーモデル、銃、コイン、弾道と命中演出の描画。

#include "Player.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "../Sys/TuningConfig.h"
#include "Arena.h"
#include "CameraRig.h"
#include "GameParameters.h"
#include "SceneLighting.h"
#include "ScreenProjection.h"

namespace {

constexpr float kModelScale = 0.024f;
/// @brief コインの半径（m）。判定半径より小さく、見た目を主張しすぎない。
constexpr float kCoinRadius = 0.34f;
/// @brief コインの円周分割数。滑らかさと頂点数の釣り合いを取る。
constexpr int kCoinSegments = 36;

/// @brief カメラとの距離からモデルの不透明度を求める。
/// @details カメラがモデル内部へ入り込むと画面が塞がるため、
///          近距離ではフェードして視界を確保する。
int CalculateDrawAlpha(const VECTOR& playerPosition,
                       const CameraRig* camera, float capsuleRadius,
                       float capsuleHeight)
{
    if (camera == nullptr) {
        return 255;
    }
    // 揺れ込みの描画位置で判定する。ばね位置だけ見ると、揺れで
    // モデルへ入ったフレームに内部が見えてしまう。
    const VECTOR cameraPosition = camera->GetDrawPosition();
    const float radius = std::clamp(capsuleRadius, 0.15f, 1.2f);
    const float height = std::clamp(capsuleHeight, 0.8f, 3.5f);
    const VECTOR bottom =
        VAdd(playerPosition, VGet(0.0f, radius, 0.0f));
    const VECTOR top = VAdd(
        playerPosition,
        VGet(0.0f, std::max(radius, height - radius), 0.0f));
    const VECTOR axis = VSub(top, bottom);
    const float axisLengthSq = VDot(axis, axis);
    const float rate = axisLengthSq > 0.000001f
                           ? std::clamp(VDot(VSub(cameraPosition, bottom),
                                             axis) /
                                            axisLengthSq,
                                        0.0f, 1.0f)
                           : 0.0f;
    const VECTOR closest = VAdd(bottom, VScale(axis, rate));
    const float distance = VSize(VSub(cameraPosition, closest));
    if (!std::isfinite(distance)) {
        return 0;
    }
    // カプセル表面から離れるほど濃くする。壁際でカメラが寄った場合は
    // モデル内部や極端なアップで画面を塞がないよう早めに消す。
    const float fadeEndDistance = radius + 0.18f;
    const float fadeStartDistance = radius + 1.25f;
    if (distance >= fadeStartDistance) {
        return 255;
    }
    const float ratio = std::clamp(
        (distance - fadeEndDistance) /
            (fadeStartDistance - fadeEndDistance),
        0.0f, 1.0f);
    const float smoothRatio = ratio * ratio * (3.0f - 2.0f * ratio);
    return static_cast<int>(255.0f * smoothRatio + 0.5f);
}

/// @brief モデルが無い場合の代替表示として箱を描く。
void DrawPlaceholder(const VECTOR& position)
{
    constexpr float kHalfWidth = 0.34f;
    constexpr float kHeight = 1.7f;
    VECTOR corners[8];
    corners[0] = VAdd(position, VGet(-kHalfWidth, 0.0f, -kHalfWidth));
    corners[1] = VAdd(position, VGet(kHalfWidth, 0.0f, -kHalfWidth));
    corners[2] = VAdd(position, VGet(kHalfWidth, 0.0f, kHalfWidth));
    corners[3] = VAdd(position, VGet(-kHalfWidth, 0.0f, kHalfWidth));
    corners[4] = VAdd(position, VGet(-kHalfWidth, kHeight, -kHalfWidth));
    corners[5] = VAdd(position, VGet(kHalfWidth, kHeight, -kHalfWidth));
    corners[6] = VAdd(position, VGet(kHalfWidth, kHeight, kHalfWidth));
    corners[7] = VAdd(position, VGet(-kHalfWidth, kHeight, kHalfWidth));

    VECTOR screenCorners[8];
    for (int i = 0; i < 8; ++i) {
        screenCorners[i] = ConvWorldPosToScreenPos(corners[i]);
    }
    constexpr int kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0},
                                   {4, 5}, {5, 6}, {6, 7}, {7, 4},
                                   {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    const unsigned int color = GetColor(255, 255, 255);
    for (const auto& edge : kEdges) {
        const VECTOR& from = screenCorners[edge[0]];
        const VECTOR& to = screenCorners[edge[1]];
        if (from.z > 0.0f && to.z > 0.0f) {
            DrawLine(static_cast<int>(from.x), static_cast<int>(from.y),
                     static_cast<int>(to.x), static_cast<int>(to.y), color);
        }
    }
}

/// @brief 0〜255へ収めた頂点色を作る。
COLOR_U8 MakeColor(int red, int green, int blue)
{
    return GetColorU8(std::clamp(red, 0, 255), std::clamp(green, 0, 255),
                      std::clamp(blue, 0, 255), 255);
}

/// @brief 頂点色へ明るさの倍率を掛ける。加算描画では暗くするほど薄くなる。
COLOR_U8 ScaleColor(const COLOR_U8& color, float rate)
{
    return MakeColor(static_cast<int>(color.r * rate + 0.5f),
                     static_cast<int>(color.g * rate + 0.5f),
                     static_cast<int>(color.b * rate + 0.5f));
}

/// @brief 2色を混ぜる。rateが0でfrom、1でtoになる。
COLOR_U8 MixColor(const COLOR_U8& from, const COLOR_U8& to, float rate)
{
    const float clampedRate = std::clamp(rate, 0.0f, 1.0f);
    return MakeColor(
        static_cast<int>(from.r + (to.r - from.r) * clampedRate + 0.5f),
        static_cast<int>(from.g + (to.g - from.g) * clampedRate + 0.5f),
        static_cast<int>(from.b + (to.b - from.b) * clampedRate + 0.5f));
}

/// @brief 長さがほぼ0なら代替ベクトルを返す正規化。
VECTOR NormalizeOr(const VECTOR& value, const VECTOR& fallback)
{
    const float length = VSize(value);
    if (length < 0.0001f) {
        return fallback;
    }
    return VScale(value, 1.0f / length);
}

/// @brief 単位軸のまわりでベクトルを回す（ロドリゲスの回転公式）。
VECTOR RotateAroundAxis(const VECTOR& value, const VECTOR& axis, float angle)
{
    const float cosine = std::cos(angle);
    const float sine = std::sin(angle);
    VECTOR result = VScale(value, cosine);
    result = VAdd(result, VScale(VCross(axis, value), sine));
    result = VAdd(result, VScale(axis, VDot(axis, value) * (1.0f - cosine)));
    return result;
}

/// @brief 固定長の頂点バッファ。毎フレーム確保せず、使い回して描く。
struct PolygonBuffer {
    static constexpr int kMaxVertices = 12288;
    std::array<VERTEX3D, kMaxVertices> vertices{};
    int vertexCount = 0;

    void Clear() { vertexCount = 0; }

    void AddVertex(const VECTOR& position, const VECTOR& normal,
                   const COLOR_U8& color)
    {
        if (vertexCount >= kMaxVertices) {
            return;
        }
        VERTEX3D& vertex = vertices[static_cast<size_t>(vertexCount++)];
        vertex.pos = position;
        vertex.norm = normal;
        vertex.dif = color;
        vertex.spc = GetColorU8(0, 0, 0, 0);
        vertex.u = vertex.v = vertex.su = vertex.sv = 0.0f;
    }

    void AddTriangle(const VECTOR& position0, const COLOR_U8& color0,
                     const VECTOR& position1, const COLOR_U8& color1,
                     const VECTOR& position2, const COLOR_U8& color2,
                     const VECTOR& normal)
    {
        AddVertex(position0, normal, color0);
        AddVertex(position1, normal, color1);
        AddVertex(position2, normal, color2);
    }

    void AddTriangle(const VECTOR& position0, const VECTOR& position1,
                     const VECTOR& position2, const VECTOR& normal,
                     const COLOR_U8& color)
    {
        AddTriangle(position0, color, position1, color, position2, color, normal);
    }

    void AddQuad(const VECTOR& position0, const COLOR_U8& color0,
                 const VECTOR& position1, const COLOR_U8& color1,
                 const VECTOR& position2, const COLOR_U8& color2,
                 const VECTOR& position3, const COLOR_U8& color3,
                 const VECTOR& normal)
    {
        AddTriangle(position0, color0, position1, color1, position2, color2, normal);
        AddTriangle(position0, color0, position2, color2, position3, color3, normal);
    }

    void AddQuad(const VECTOR& position0, const VECTOR& position1,
                 const VECTOR& position2, const VECTOR& position3,
                 const VECTOR& normal, const COLOR_U8& color)
    {
        AddQuad(position0, color, position1, color, position2, color, position3,
                color, normal);
    }

    void Draw() const
    {
        if (vertexCount < 3) {
            return;
        }
        DrawPolygon3D(const_cast<VERTEX3D*>(vertices.data()), vertexCount / 3,
                      DX_NONE_GRAPH, FALSE);
    }
};

/// @brief コイン面の2軸と法線。回転した円盤の向きを表す。
struct CoinBasis {
    VECTOR axisU = VGet(1.0f, 0.0f, 0.0f);
    VECTOR axisV = VGet(0.0f, 1.0f, 0.0f);
    VECTOR normal = VGet(0.0f, 0.0f, 1.0f);
};

/// @brief 投げた瞬間の右方向を軸に、倒れ込みと面内の回転から向きを作る。
CoinBasis MakeCoinBasis(const VECTOR& spinAxis, float flipAngle, float spinAngle)
{
    const VECTOR axis = NormalizeOr(spinAxis, VGet(1.0f, 0.0f, 0.0f));
    const VECTOR flippedUp =
        RotateAroundAxis(VGet(0.0f, 1.0f, 0.0f), axis, flipAngle);
    const float cosine = std::cos(spinAngle);
    const float sine = std::sin(spinAngle);
    CoinBasis basis;
    basis.axisU = VAdd(VScale(axis, cosine), VScale(flippedUp, sine));
    basis.axisV = VAdd(VScale(axis, -sine), VScale(flippedUp, cosine));
    basis.normal = NormalizeOr(VCross(basis.axisU, basis.axisV),
                               VGet(0.0f, 0.0f, 1.0f));
    return basis;
}

/// @brief コイン面上の点を求める。offsetは法線方向の浮かせ量。
VECTOR PointOnCoin(const VECTOR& center, const CoinBasis& basis, float radius,
                   float angle, float offset)
{
    VECTOR point = center;
    point = VAdd(point, VScale(basis.axisU, std::cos(angle) * radius));
    point = VAdd(point, VScale(basis.axisV, std::sin(angle) * radius));
    point = VAdd(point, VScale(basis.normal, offset));
    return point;
}

/// @brief 金色の階調。ジャスト中は白へ寄せて白熱させる。
struct CoinPalette {
    COLOR_U8 deep;
    COLOR_U8 base;
    COLOR_U8 bright;
    COLOR_U8 pale;
    COLOR_U8 patternDark;
    COLOR_U8 patternBright;
};

CoinPalette MakeCoinPalette(bool isJust, float pulse)
{
    CoinPalette palette;
    palette.deep = MakeColor(138, 86, 16);
    palette.base = MakeColor(214, 154, 34);
    palette.bright = MakeColor(255, 206, 74);
    palette.pale = MakeColor(255, 240, 172);
    palette.patternDark = MakeColor(122, 74, 12);
    palette.patternBright = MakeColor(255, 226, 128);
    if (isJust) {
        // 青へは振らず、金色のまま白熱させる。影色だけ残して立体感を保つ。
        const COLOR_U8 whiteHot = MakeColor(255, 252, 228);
        const float heat = 0.42f + 0.28f * pulse;
        palette.deep = MixColor(palette.deep, whiteHot, 0.18f);
        palette.base = MixColor(palette.base, whiteHot, heat);
        palette.bright = MixColor(palette.bright, whiteHot, heat + 0.18f);
        palette.pale = MixColor(palette.pale, whiteHot, 0.75f);
        palette.patternDark = MixColor(palette.patternDark, whiteHot, 0.10f);
        palette.patternBright = MixColor(palette.patternBright, whiteHot, 0.65f);
    }
    return palette;
}

/// @brief 疑似光源の方向。ライティング無効のため、頂点色で陰影を作る。
VECTOR LightDirection()
{
    return NormalizeOr(VGet(-0.35f, 0.65f, -0.67f), VGet(0.0f, 1.0f, 0.0f));
}

/// @brief 円盤の扇形を足す。縁の色は光の当たる向きで明るくし、反射感を出す。
void AddDisc(PolygonBuffer& buffer, const VECTOR& center, const CoinBasis& basis,
             float radius, float offset, int segments, const COLOR_U8& centerColor,
             const COLOR_U8& edgeDarkColor, const COLOR_U8& edgeBrightColor,
             float highlightAngle)
{
    const VECTOR centerPoint = VAdd(center, VScale(basis.normal, offset));
    for (int i = 0; i < segments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / segments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / segments;
        const float sheen0 = 0.5f + 0.5f * std::cos(angle0 - highlightAngle);
        const float sheen1 = 0.5f + 0.5f * std::cos(angle1 - highlightAngle);
        buffer.AddTriangle(
            centerPoint, centerColor,
            PointOnCoin(center, basis, radius, angle0, offset),
            MixColor(edgeDarkColor, edgeBrightColor, sheen0 * sheen0),
            PointOnCoin(center, basis, radius, angle1, offset),
            MixColor(edgeDarkColor, edgeBrightColor, sheen1 * sheen1),
            basis.normal);
    }
}

/// @brief 円環を足す。模様の輪や発光リングに使う。
void AddAnnulus(PolygonBuffer& buffer, const VECTOR& center,
                const CoinBasis& basis, float innerRadius, float outerRadius,
                float offset, int segments, const COLOR_U8& innerColor,
                const COLOR_U8& outerColor)
{
    for (int i = 0; i < segments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / segments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / segments;
        buffer.AddQuad(PointOnCoin(center, basis, innerRadius, angle0, offset),
                       innerColor,
                       PointOnCoin(center, basis, outerRadius, angle0, offset),
                       outerColor,
                       PointOnCoin(center, basis, outerRadius, angle1, offset),
                       outerColor,
                       PointOnCoin(center, basis, innerRadius, angle1, offset),
                       innerColor, basis.normal);
    }
}

/// @brief 星形の模様を足す。暗い下地を少し大きく敷き、彫りの縁に見せる。
void AddStarPattern(PolygonBuffer& buffer, const VECTOR& center,
                    const CoinBasis& basis, float offset, float scale,
                    const CoinPalette& palette, float brightness)
{
    constexpr int kPointCount = 10;
    for (int layer = 0; layer < 2; ++layer) {
        const float layerScale = (layer == 0 ? 1.22f : 1.0f) * scale;
        const float layerOffset = offset + (layer == 0 ? 0.0015f : 0.004f) *
                                               (offset >= 0.0f ? 1.0f : -1.0f);
        const COLOR_U8 color = ScaleColor(
            layer == 0 ? palette.patternDark : palette.patternBright, brightness);
        const VECTOR centerPoint = VAdd(center, VScale(basis.normal, layerOffset));
        for (int i = 0; i < kPointCount; ++i) {
            const float angle0 = DX_PI_F * 0.5f + DX_PI_F * 2.0f * i / kPointCount;
            const float angle1 =
                DX_PI_F * 0.5f + DX_PI_F * 2.0f * (i + 1) / kPointCount;
            const float radius0 = (i % 2 == 0 ? 0.138f : 0.060f) * layerScale;
            const float radius1 = (i % 2 == 0 ? 0.060f : 0.138f) * layerScale;
            buffer.AddTriangle(
                centerPoint,
                PointOnCoin(center, basis, radius0, angle0, layerOffset),
                PointOnCoin(center, basis, radius1, angle1, layerOffset),
                basis.normal, color);
        }
    }
}

/// @brief 菱形の模様を足す。裏面はこちらにして、表裏を見分けられるようにする。
void AddDiamondPattern(PolygonBuffer& buffer, const VECTOR& center,
                       const CoinBasis& basis, float offset, float scale,
                       const CoinPalette& palette, float brightness)
{
    constexpr float kAngles[4] = {DX_PI_F * 0.5f, 0.0f, -DX_PI_F * 0.5f, DX_PI_F};
    constexpr float kRadii[4] = {0.148f, 0.102f, 0.148f, 0.102f};
    for (int layer = 0; layer < 2; ++layer) {
        const float layerScale = (layer == 0 ? 1.22f : 1.0f) * scale;
        const float layerOffset = offset + (layer == 0 ? 0.0015f : 0.004f) *
                                               (offset >= 0.0f ? 1.0f : -1.0f);
        const COLOR_U8 color = ScaleColor(
            layer == 0 ? palette.patternDark : palette.patternBright, brightness);
        const VECTOR centerPoint = VAdd(center, VScale(basis.normal, layerOffset));
        for (int i = 0; i < 4; ++i) {
            const int next = (i + 1) % 4;
            buffer.AddTriangle(
                centerPoint,
                PointOnCoin(center, basis, kRadii[i] * layerScale, kAngles[i],
                            layerOffset),
                PointOnCoin(center, basis, kRadii[next] * layerScale, kAngles[next],
                            layerOffset),
                basis.normal, color);
        }
    }
}

/// @brief 厚みと縁と表裏の模様を持つ金貨1枚を足す。
void AddCoinBody(PolygonBuffer& buffer, const VECTOR& center,
                 const CoinBasis& basis, float scale, const CoinPalette& palette)
{
    const float radius = kCoinRadius * scale;
    const float faceRadius = 0.305f * scale;
    const float halfThickness = 0.030f * scale;
    const float bevelOffset = 0.013f * scale;
    const VECTOR light = LightDirection();
    const float highlightAngle =
        std::atan2(VDot(light, basis.axisV), VDot(light, basis.axisU));

    // 表と裏。光へ向いた面ほど明るくし、縁へ向けて反射の帯を走らせる。
    for (int sideIndex = 0; sideIndex < 2; ++sideIndex) {
        const float side = sideIndex == 0 ? 1.0f : -1.0f;
        const VECTOR faceNormal = VScale(basis.normal, side);
        const float brightness =
            0.60f + 0.52f * std::max(0.0f, VDot(faceNormal, light));
        const float offset = side * halfThickness;
        AddDisc(buffer, center, basis, faceRadius, offset, kCoinSegments,
                ScaleColor(palette.base, brightness),
                ScaleColor(palette.deep, brightness),
                ScaleColor(palette.pale, brightness), highlightAngle);

        const float patternOffset = offset + side * 0.002f;
        AddAnnulus(buffer, center, basis, 0.248f * scale, 0.280f * scale,
                   patternOffset, kCoinSegments,
                   ScaleColor(palette.patternBright, brightness),
                   ScaleColor(palette.patternDark, brightness));
        AddAnnulus(buffer, center, basis, 0.168f * scale, 0.190f * scale,
                   patternOffset, kCoinSegments,
                   ScaleColor(palette.patternDark, brightness),
                   ScaleColor(palette.patternBright, brightness));
        if (side > 0.0f) {
            AddStarPattern(buffer, center, basis, patternOffset, scale, palette,
                           brightness);
        } else {
            AddDiamondPattern(buffer, center, basis, patternOffset, scale, palette,
                              brightness);
        }
        // 輪の間へ小さな菱形を並べ、刻印らしくする。
        for (int i = 0; i < 8; ++i) {
            const float angle = DX_PI_F * 2.0f * i / 8.0f + DX_PI_F / 8.0f;
            const float dotOffset = patternOffset + side * 0.002f;
            const COLOR_U8 dotColor =
                ScaleColor(palette.patternDark, brightness);
            buffer.AddQuad(
                PointOnCoin(center, basis, 0.219f * scale, angle, dotOffset),
                PointOnCoin(center, basis, 0.219f * scale,
                            angle + 0.085f, dotOffset),
                PointOnCoin(center, basis, 0.238f * scale, angle, dotOffset),
                PointOnCoin(center, basis, 0.219f * scale,
                            angle - 0.085f, dotOffset),
                basis.normal, dotColor);
        }
        AddDisc(buffer, center, basis, 0.030f * scale,
                patternOffset + side * 0.005f, 12,
                ScaleColor(palette.pale, brightness),
                ScaleColor(palette.bright, brightness),
                ScaleColor(palette.pale, brightness), highlightAngle);
    }

    // 面取りと側面。側面は半径を交互に変えて、硬貨のギザギザした縁にする。
    for (int i = 0; i < kCoinSegments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / kCoinSegments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / kCoinSegments;
        const float midAngle = (angle0 + angle1) * 0.5f;
        const VECTOR radial = VAdd(VScale(basis.axisU, std::cos(midAngle)),
                                   VScale(basis.axisV, std::sin(midAngle)));
        const float rimBrightness =
            0.45f + 0.75f * std::max(0.0f, VDot(radial, light));
        const float reedRate = (i % 2 == 0) ? 1.0f : 0.965f;
        const float edgeRadius = radius * reedRate;
        const COLOR_U8 bevelColor = ScaleColor(palette.bright, rimBrightness);
        const COLOR_U8 sideColor =
            ScaleColor(i % 2 == 0 ? palette.base : palette.deep, rimBrightness);

        buffer.AddQuad(PointOnCoin(center, basis, faceRadius, angle0, halfThickness),
                       PointOnCoin(center, basis, edgeRadius, angle0, bevelOffset),
                       PointOnCoin(center, basis, edgeRadius, angle1, bevelOffset),
                       PointOnCoin(center, basis, faceRadius, angle1, halfThickness),
                       radial, bevelColor);
        buffer.AddQuad(PointOnCoin(center, basis, edgeRadius, angle0, bevelOffset),
                       PointOnCoin(center, basis, edgeRadius, angle0, -bevelOffset),
                       PointOnCoin(center, basis, edgeRadius, angle1, -bevelOffset),
                       PointOnCoin(center, basis, edgeRadius, angle1, bevelOffset),
                       radial, sideColor);
        buffer.AddQuad(
            PointOnCoin(center, basis, edgeRadius, angle0, -bevelOffset),
            PointOnCoin(center, basis, faceRadius, angle0, -halfThickness),
            PointOnCoin(center, basis, faceRadius, angle1, -halfThickness),
            PointOnCoin(center, basis, edgeRadius, angle1, -bevelOffset), radial,
            ScaleColor(bevelColor, 0.78f));
    }
}

/// @brief カメラへ向いた細い帯を足す。残像と反射ガイドの光跡に使う。
void AddRibbonSegment(PolygonBuffer& buffer, const VECTOR& from, const VECTOR& to,
                      float widthFrom, float widthTo, const VECTOR& cameraPosition,
                      const COLOR_U8& colorFrom, const COLOR_U8& colorTo)
{
    const VECTOR direction = VSub(to, from);
    const VECTOR midpoint = VScale(VAdd(from, to), 0.5f);
    const VECTOR viewDirection = VSub(midpoint, cameraPosition);
    const VECTOR side = NormalizeOr(VCross(direction, viewDirection),
                                    VGet(0.0f, 1.0f, 0.0f));
    buffer.AddQuad(VAdd(from, VScale(side, widthFrom)), colorFrom,
                   VAdd(to, VScale(side, widthTo)), colorTo,
                   VSub(to, VScale(side, widthTo)), colorTo,
                   VSub(from, VScale(side, widthFrom)), colorFrom,
                   NormalizeOr(viewDirection, VGet(0.0f, 0.0f, 1.0f)));
}

/// @brief カメラへ向いた菱形の輪郭を足す。反射候補の目印に使う。
void AddDiamondMarker(PolygonBuffer& buffer, const VECTOR& center,
                      const VECTOR& cameraPosition, float size,
                      const COLOR_U8& color)
{
    const VECTOR viewDirection =
        NormalizeOr(VSub(center, cameraPosition), VGet(0.0f, 0.0f, 1.0f));
    const VECTOR right = NormalizeOr(VCross(VGet(0.0f, 1.0f, 0.0f), viewDirection),
                                     VGet(1.0f, 0.0f, 0.0f));
    const VECTOR up = VCross(viewDirection, right);
    const VECTOR points[4] = {
        VAdd(center, VScale(up, size)),
        VAdd(center, VScale(right, size * 0.72f)),
        VSub(center, VScale(up, size)),
        VSub(center, VScale(right, size * 0.72f)),
    };
    for (int i = 0; i < 4; ++i) {
        AddRibbonSegment(buffer, points[i], points[(i + 1) % 4], 0.020f, 0.020f,
                         cameraPosition, color, color);
    }
    // 中心の小さな菱形で、狙う一点をはっきりさせる。
    const float innerSize = size * 0.20f;
    buffer.AddQuad(VAdd(center, VScale(up, innerSize)),
                   VAdd(center, VScale(right, innerSize * 0.72f)),
                   VSub(center, VScale(up, innerSize)),
                   VSub(center, VScale(right, innerSize * 0.72f)), viewDirection,
                   color);
}

/// @brief 小さな十字のきらめきを足す。
void AddSparkle(PolygonBuffer& buffer, const VECTOR& center,
                const VECTOR& cameraPosition, float size, const COLOR_U8& color)
{
    const VECTOR viewDirection =
        NormalizeOr(VSub(center, cameraPosition), VGet(0.0f, 0.0f, 1.0f));
    const VECTOR right = NormalizeOr(VCross(VGet(0.0f, 1.0f, 0.0f), viewDirection),
                                     VGet(1.0f, 0.0f, 0.0f));
    const VECTOR up = VCross(viewDirection, right);
    const float thickness = size * 0.16f;
    buffer.AddQuad(VAdd(center, VScale(up, size)),
                   VAdd(center, VScale(right, thickness)),
                   VSub(center, VScale(up, size)),
                   VSub(center, VScale(right, thickness)), viewDirection, color);
    buffer.AddQuad(VAdd(center, VScale(right, size)),
                   VSub(center, VScale(up, thickness)),
                   VSub(center, VScale(right, size)),
                   VAdd(center, VScale(up, thickness)), viewDirection, color);
}

/// @brief 色成分を取り出す。GetColorの並びに合わせる。
COLOR_U8 ColorFromPacked(unsigned int color)
{
    return MakeColor(static_cast<int>((color >> 16) & 0xFFu),
                     static_cast<int>((color >> 8) & 0xFFu),
                     static_cast<int>(color & 0xFFu));
}

/// @brief カメラへ向いた2軸を求める。閃光と輪の共通処理。
void CameraFacingBasis(const VECTOR& center, const VECTOR& cameraPosition,
                       VECTOR& right, VECTOR& up, VECTOR& viewDirection)
{
    viewDirection =
        NormalizeOr(VSub(center, cameraPosition), VGet(0.0f, 0.0f, 1.0f));
    right = NormalizeOr(VCross(VGet(0.0f, 1.0f, 0.0f), viewDirection),
                        VGet(1.0f, 0.0f, 0.0f));
    up = VCross(viewDirection, right);
}

/// @brief 命中点の閃光を足す。中心の円盤と放射状の棘を重ねる。
/// @param rate 残り時間の割合。1で発生直後、0で消滅。
void AddHitFlashShape(PolygonBuffer& buffer, const VECTOR& center,
                      const VECTOR& cameraPosition, float radius, float rate,
                      float seed, int spikeCount, const COLOR_U8& color)
{
    VECTOR right;
    VECTOR up;
    VECTOR viewDirection;
    CameraFacingBasis(center, cameraPosition, right, up, viewDirection);
    // 発生直後に最大へ弾け、すぐ縮む。中心は白く、縁は色を残す。
    const float burst = 0.55f + 0.65f * (1.0f - rate);
    const float discRadius = radius * 0.52f * burst;
    const COLOR_U8 coreColor =
        ScaleColor(MixColor(color, MakeColor(255, 252, 240), 0.75f),
                   0.85f * rate);
    const COLOR_U8 edgeColor = ScaleColor(color, 0.10f * rate);
    constexpr int kDiscSegments = 20;
    for (int i = 0; i < kDiscSegments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / kDiscSegments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / kDiscSegments;
        const VECTOR point0 = VAdd(
            center, VAdd(VScale(right, std::cos(angle0) * discRadius),
                         VScale(up, std::sin(angle0) * discRadius)));
        const VECTOR point1 = VAdd(
            center, VAdd(VScale(right, std::cos(angle1) * discRadius),
                         VScale(up, std::sin(angle1) * discRadius)));
        buffer.AddTriangle(center, coreColor, point0, edgeColor, point1,
                           edgeColor, viewDirection);
    }
    // 棘は長短を交互にし、少し回しながら伸ばす。単調な十字にしない。
    for (int i = 0; i < spikeCount; ++i) {
        const float angle = seed + DX_PI_F * 2.0f * i /
                                       static_cast<float>(spikeCount) +
                            (1.0f - rate) * 0.35f;
        const VECTOR direction =
            VAdd(VScale(right, std::cos(angle)), VScale(up, std::sin(angle)));
        const VECTOR side =
            VAdd(VScale(right, -std::sin(angle)), VScale(up, std::cos(angle)));
        const float length =
            radius * burst * (i % 2 == 0 ? 1.0f : 0.62f);
        const float halfWidth = radius * 0.055f;
        const VECTOR base = VAdd(center, VScale(direction, discRadius * 0.35f));
        buffer.AddTriangle(VAdd(base, VScale(side, halfWidth)),
                           ScaleColor(color, 0.75f * rate),
                           VAdd(center, VScale(direction, length)),
                           ScaleColor(color, 0.05f * rate),
                           VSub(base, VScale(side, halfWidth)),
                           ScaleColor(color, 0.75f * rate), viewDirection);
    }
}

/// @brief 帯状の輪を足す。水平の地面リングとカメラ向きリングの両方に使う。
void AddRingBand(PolygonBuffer& buffer, const VECTOR& center,
                 const VECTOR& axisU, const VECTOR& axisV,
                 const VECTOR& normal, float radius, float thickness,
                 const COLOR_U8& color, int segments)
{
    const float innerRadius = std::max(0.0f, radius - thickness * 0.5f);
    const float outerRadius = radius + thickness * 0.5f;
    const COLOR_U8 innerColor = ScaleColor(color, 0.35f);
    for (int i = 0; i < segments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / segments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / segments;
        const auto point = [&](float r, float angle) {
            return VAdd(center,
                        VAdd(VScale(axisU, std::cos(angle) * r),
                             VScale(axisV, std::sin(angle) * r)));
        };
        buffer.AddQuad(point(innerRadius, angle0), innerColor,
                       point(outerRadius, angle0), color,
                       point(outerRadius, angle1), color,
                       point(innerRadius, angle1), innerColor, normal);
    }
}

/// @brief 向きを持った箱を足す。銃の部品に使う。
void AddOrientedBox(PolygonBuffer& buffer, const VECTOR& center,
                    const VECTOR& axisX, const VECTOR& axisY, const VECTOR& axisZ,
                    float halfX, float halfY, float halfZ,
                    const COLOR_U8& baseColor)
{
    VECTOR corners[8];
    for (int i = 0; i < 8; ++i) {
        VECTOR corner = center;
        corner = VAdd(corner, VScale(axisX, (i & 1) ? halfX : -halfX));
        corner = VAdd(corner, VScale(axisY, (i & 2) ? halfY : -halfY));
        corner = VAdd(corner, VScale(axisZ, (i & 4) ? halfZ : -halfZ));
        corners[i] = corner;
    }
    // 面ごとに明るさを変え、単色でも立体に見せる。
    buffer.AddQuad(corners[1], corners[5], corners[7], corners[3], axisX,
                   ScaleColor(baseColor, 0.88f));
    buffer.AddQuad(corners[4], corners[0], corners[2], corners[6],
                   VScale(axisX, -1.0f), ScaleColor(baseColor, 0.62f));
    buffer.AddQuad(corners[2], corners[3], corners[7], corners[6], axisY,
                   ScaleColor(baseColor, 1.18f));
    buffer.AddQuad(corners[0], corners[4], corners[5], corners[1],
                   VScale(axisY, -1.0f), ScaleColor(baseColor, 0.45f));
    buffer.AddQuad(corners[4], corners[6], corners[7], corners[5], axisZ,
                   ScaleColor(baseColor, 0.98f));
    buffer.AddQuad(corners[0], corners[1], corners[3], corners[2],
                   VScale(axisZ, -1.0f), ScaleColor(baseColor, 0.55f));
}

/// @brief 前方へ伸びる多角柱を足す。銃身とマズルに使う。
void AddForwardPrism(PolygonBuffer& buffer, const VECTOR& startCenter,
                     const VECTOR& endCenter, const VECTOR& right,
                     const VECTOR& up, const VECTOR& forward, float radius,
                     int segments, const COLOR_U8& baseColor,
                     const COLOR_U8& capColor)
{
    const VECTOR light = LightDirection();
    for (int i = 0; i < segments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / segments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / segments;
        const VECTOR radial0 = VAdd(VScale(right, std::cos(angle0)),
                                    VScale(up, std::sin(angle0)));
        const VECTOR radial1 = VAdd(VScale(right, std::cos(angle1)),
                                    VScale(up, std::sin(angle1)));
        const VECTOR midRadial = NormalizeOr(VAdd(radial0, radial1), up);
        const float brightness =
            0.55f + 0.65f * std::max(0.0f, VDot(midRadial, light));
        buffer.AddQuad(VAdd(startCenter, VScale(radial0, radius)),
                       VAdd(endCenter, VScale(radial0, radius)),
                       VAdd(endCenter, VScale(radial1, radius)),
                       VAdd(startCenter, VScale(radial1, radius)), midRadial,
                       ScaleColor(baseColor, brightness));
        buffer.AddTriangle(endCenter,
                           VAdd(endCenter, VScale(radial0, radius)),
                           VAdd(endCenter, VScale(radial1, radius)), forward,
                           capColor);
    }
    // 銃口の穴は暗い小円で表す。
    const VECTOR boreCenter = VAdd(endCenter, VScale(forward, 0.003f));
    for (int i = 0; i < segments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / segments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / segments;
        const VECTOR radial0 = VAdd(VScale(right, std::cos(angle0)),
                                    VScale(up, std::sin(angle0)));
        const VECTOR radial1 = VAdd(VScale(right, std::cos(angle1)),
                                    VScale(up, std::sin(angle1)));
        buffer.AddTriangle(boreCenter,
                           VAdd(boreCenter, VScale(radial0, radius * 0.45f)),
                           VAdd(boreCenter, VScale(radial1, radius * 0.45f)),
                           forward, MakeColor(8, 8, 10));
    }
}

} // namespace

void Player::Draw(bool isMonochrome) const
{
    const PlayerTuning& tuning = tuningConfig_->GetValues().player;
    // 影パスではカメラ接近で薄くする透明度を掛けない。
    // 薄くなった分だけ影まで薄くなったり消えたりするため。
    const int drawAlpha =
        SceneLighting::IsInShadowPass()
            ? 255
            : CalculateDrawAlpha(position_, camera_,
                                 GetCapsuleRadius(), GetCapsuleHeight());
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, drawAlpha);
    if (baseModelHandle_ != -1) {
        const VECTOR forward =
            VGet(std::sin(currentYaw_), 0.0f, std::cos(currentYaw_));
        const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
        VECTOR drawPosition = position_;
        drawPosition = VAdd(drawPosition, VScale(right, tuning.offset.x));
        drawPosition.y += tuning.offset.y;
        drawPosition = VAdd(drawPosition, VScale(forward, tuning.offset.z));
        // 腰移動の正規化補正。足元オフセットとは別に1回だけ足す。
        drawPosition = VAdd(drawPosition, rootMotionCorrection_);
        // アニメーションが無いモデル（VRM取込直後など）は、
        // 静止ポーズのまま滑らないよう上下動と前傾を付ける。
        float pitch = 0.0f;
        if (lowerAnimation_.currentAttachIndex == -1) {
            const float speed = VSize(horizontalVelocity_);
            const float phase = lowerAnimation_.currentTimeSeconds;
            if (speed > 0.5f && isOnGround_) {
                drawPosition.y +=
                    std::abs(std::sin(phase * 9.0f)) * 0.07f;
                pitch = 0.10f;
            } else if (isOnGround_) {
                drawPosition.y += std::sin(phase * 2.0f) * 0.015f;
            }
        }
        // アニメーションの単位違いで装着前後で大きさが変わらない
        // よう、描画倍率へ補正を掛ける（通常は1）。
        const float modelScale =
            tuning.scale * AnimationScaleCorrection();
        MV1SetPosition(baseModelHandle_, drawPosition);
        MV1SetScale(baseModelHandle_,
                    VGet(modelScale, modelScale, modelScale));
        // 既定ではモデルの正面がヨー角と180度ずれているため180度を足す。
        MV1SetRotationXYZ(
            baseModelHandle_,
            VGet(pitch,
                 currentYaw_ + tuning.yawOffsetDegrees * DX_PI_F / 180.0f,
                 0.0f));
        // 髪・スカート等の薄い板ポリゴンは両面表示が前提のため、
        // キャラクター描画中だけ裏面カリングを切る。
        SetUseBackCulling(FALSE);
        SceneLighting::ApplyModelShadowFloor(baseModelHandle_,
                                             tuningConfig_->GetValues());
        // WIPEOUT中は白黒映画のように、明暗を残したモノクロで描く。
        // 輪郭光の加算描画も含め、破棄時に元の色へ戻る。
        const SceneLighting::ScopedModelMonochrome monochrome(
            isMonochrome ? baseModelHandle_ : -1);
        (void)monochrome; // 破棄時に元の色へ戻すための保持。
        // 輪郭光の近似。わずかに拡大した像を薄く加算し、
        // 暗い背景でもシルエットが読めるようにする。
        // WIPEOUT中は拡大した像の加算描画を省いて軽くする。
        // トゥーンの輪郭線。本体よりわずかに拡大した像を輪郭色で
        // 先に描き、本体で内側を覆って縁だけを残す。WIPEOUT中と
        // 影パスでは描かない（モノクロの階調と影の形を保つため）。
        const bool toonShaderAvailable =
            !isMonochrome && !SceneLighting::IsInShadowPass() &&
            SceneLighting::IsToonShaderAvailable(
                baseModelHandle_, tuningConfig_->GetValues());
        // 輪郭光は輪郭線より先に描く。後に描くと加算された像が
        // 輪郭線を覆って消してしまう。段階シェーディングが使える
        // 場合は輪郭光もシェーダー側で出すため、拡大像は省く。
        const float rimStrength =
            isMonochrome || SceneLighting::IsInShadowPass() ||
                    toonShaderAvailable
                ? 0.0f
                : std::clamp(tuningConfig_->GetValues()
                                 .lights.modelRimLightStrength,
                             0.0f, 1.5f);
        if (rimStrength > 0.01f) {
            const float rimScale = modelScale * 1.018f;
            MV1SetScale(baseModelHandle_,
                        VGet(rimScale, rimScale, rimScale));
            SetDrawBlendMode(
                DX_BLENDMODE_ADD,
                static_cast<int>(rimStrength * 36.0f * drawAlpha / 255.0f));
            MV1DrawModel(baseModelHandle_);
            MV1SetScale(baseModelHandle_,
                        VGet(modelScale, modelScale, modelScale));
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, drawAlpha);
        }
        const float toonOutlineFactor =
            isMonochrome || SceneLighting::IsInShadowPass()
                ? 1.0f
                : SceneLighting::ToonOutlineScaleFactor(
                      tuningConfig_->GetValues());
        if (toonOutlineFactor > 1.0f &&
            !SceneLighting::DrawToonOutlineModel(
                baseModelHandle_, tuningConfig_->GetValues(), drawAlpha)) {
            const float outlineScale = modelScale * toonOutlineFactor;
            MV1SetScale(baseModelHandle_,
                        VGet(outlineScale, outlineScale, outlineScale));
            SceneLighting::BeginToonOutline(tuningConfig_->GetValues(),
                                            drawAlpha);
            MV1DrawModel(baseModelHandle_);
            SceneLighting::EndToonOutline();
            MV1SetScale(baseModelHandle_,
                        VGet(modelScale, modelScale, modelScale));
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, drawAlpha);
        }
        if (isMonochrome || SceneLighting::IsInShadowPass()) {
            // ソフトシャドウの深度パスでは深度シェーダーで描く。
            // それ以外は通常のモデル描画になる。
            SceneLighting::DrawShadowCasterModel(baseModelHandle_);
        } else {
            SceneLighting::DrawToonModel(baseModelHandle_,
                                         tuningConfig_->GetValues(),
                                         1.0f, drawAlpha);
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, drawAlpha);
        }
        // 本体の上へソフトシャドウを乗算で重ねる。影パス中や
        // ソフトシャドウ無効時は中で何もしない。
        SceneLighting::DrawSoftShadowOverlayModel(baseModelHandle_,
                                                  drawAlpha);
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, drawAlpha);
        // 障害物に隠れているときだけ、壁越しにシルエットを出して
        // 自分の位置が分かるようにする。WIPEOUT中は出さない。
        // カメラがモデルへ寄ってフェードしている間は、障害物の
        // 向こうにいる場合が多いため、完全には消さず薄く出す。
        // 濃く見えている間だけに限ると、隠れたときほど出なかった。
        const auto& uiTuning = tuningConfig_->GetValues().ui;
        if (!isMonochrome && !SceneLighting::IsInShadowPass() &&
            !SceneLighting::IsInReflectionPass() && drawAlpha >= 40 &&
            uiTuning.showOccludedOutline &&
            uiTuning.occludedOutlineStrength > 0.01f) {
            const VECTOR cameraPosition =
                camera_ != nullptr ? camera_->GetDrawPosition()
                                   : GetCameraPosition();
            const float occludedRate = Arena::OccludedRateFromCamera(
                cameraPosition, position_, GetCapsuleHeight(),
                GetCapsuleRadius());
            // 敵と同じく、遮蔽率の境界で点滅しないよう滑らかに出す。
            const float occludedFade = std::clamp(
                (occludedRate - 0.18f) / 0.42f, 0.0f, 1.0f);
            const float occludedSmooth = occludedFade * occludedFade *
                                         (3.0f - 2.0f * occludedFade);
            if (occludedSmooth > 0.01f) {
                const TuningColor& outlineColor =
                    uiTuning.occludedPlayerColor;
                const float outlineScale = modelScale * 1.035f;
                MV1SetScale(baseModelHandle_,
                            VGet(outlineScale, outlineScale,
                                 outlineScale));
                SetDrawBright(outlineColor.red, outlineColor.green,
                              outlineColor.blue);
                SetDrawBlendMode(
                    DX_BLENDMODE_ADD,
                    static_cast<int>(std::clamp(
                        uiTuning.occludedOutlineStrength *
                            occludedSmooth * 150.0f,
                        0.0f, 255.0f)));
                SetUseZBuffer3D(FALSE);
                SetWriteZBuffer3D(FALSE);
                // 発光として描く。ライティングと影を受ける状態の
                // ままだと暗い側では加算してもほぼ見えなかった。
                SceneLighting::SetReceiverEnabled(false);
                MV1DrawModel(baseModelHandle_);
                SceneLighting::SetReceiverEnabled(true);
                SetWriteZBuffer3D(TRUE);
                SetUseZBuffer3D(TRUE);
                SetDrawBright(255, 255, 255);
                MV1SetScale(baseModelHandle_,
                            VGet(modelScale, modelScale, modelScale));
                SetDrawBlendMode(DX_BLENDMODE_ALPHA, drawAlpha);
            }
        }
        SetUseBackCulling(TRUE);
    } else if (!SceneLighting::IsInShadowPass()) {
        // 代替の線描画を深度テクスチャへ書くと影が壊れるため、
        // 影パスでは描かない。
        DrawPlaceholder(position_);
    }
#ifdef _DEBUG
    if (!SceneLighting::IsInShadowPass() &&
        !SceneLighting::IsInReflectionPass()) {
        // 当たり判定カプセルを線で表示する。Releaseでは表示しない。
        // 影パスでは深度テクスチャへ線を書かない。
        const float radius = GetCapsuleRadius();
        const VECTOR bottom =
            VAdd(position_, VGet(0.0f, radius, 0.0f));
        const VECTOR top = VAdd(
            position_,
            VGet(0.0f, GetCapsuleHeight() - radius, 0.0f));
        constexpr int kSegments = 16;
        for (int i = 0; i < kSegments; ++i) {
            const float angle0 = DX_PI_F * 2.0f * i / kSegments;
            const float angle1 = DX_PI_F * 2.0f * (i + 1) / kSegments;
            const VECTOR offset0 = VGet(std::cos(angle0) * radius, 0.0f,
                                        std::sin(angle0) * radius);
            const VECTOR offset1 = VGet(std::cos(angle1) * radius, 0.0f,
                                        std::sin(angle1) * radius);
            DrawLine3D(VAdd(bottom, offset0), VAdd(bottom, offset1),
                       GetColor(0, 255, 255));
            DrawLine3D(VAdd(top, offset0), VAdd(top, offset1),
                       GetColor(0, 255, 255));
            if (i % 4 == 0) {
                DrawLine3D(VAdd(bottom, offset0), VAdd(top, offset0),
                           GetColor(0, 255, 255));
            }
        }
    }
#endif
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void Player::DrawCoins() const
{
    // 頂点バッファは使い回し、毎フレームの確保を避ける。
    static PolygonBuffer trailBuffer;
    static PolygonBuffer coinBuffer;
    static PolygonBuffer overlayBuffer;
    trailBuffer.Clear();
    coinBuffer.Clear();
    overlayBuffer.Clear();

    const VECTOR cameraPosition =
        camera_ != nullptr ? camera_->GetPosition()
                           : VAdd(position_, VGet(0.0f, 2.0f, -6.0f));
    const float coinRadiusScale =
        tuningConfig_->GetValues().coin.radius / kCoinRadius;
    const COLOR_U8 goldGlow = MakeColor(255, 196, 70);
    const COLOR_U8 paleGlow = MakeColor(255, 244, 190);
    // 軌跡と発光も「VFXの量」と品質へ連動させる。0ならコイン本体だけ残す。
    // スローモーション中は軌跡を少し濃くし、頂点へ向かう流れを読めるようにする。
    const float vfxAmount = GetVfxAmount();
    const float trailScale =
        std::min(vfxAmount, 1.6f) * (IsCoinSlowMotionActive() ? 1.25f : 1.0f);

    for (const Coin& coin : coins_) {
        if (!coin.isAlive) {
            continue;
        }
        const bool isJust =
            std::abs(coin.velocity.y) <=
            std::max(0.05f, tuningConfig_->GetValues()
                                .coin.justVerticalSpeedThreshold);
        const float pulse =
            0.5f + 0.5f * std::sin(coin.ageSeconds * 26.0f);
        const float coinScale =
            (isJust ? 1.10f + 0.05f * pulse : 1.0f) * coinRadiusScale;
        const CoinBasis basis =
            MakeCoinBasis(coin.spinAxis, coin.flipAngle, coin.spinAngle);
        const CoinPalette palette = MakeCoinPalette(isJust, pulse);

        if (coin.isPlaced) {
            // 置きコインは地面に寝かせ、起爆範囲の輪と短い光の柱で
            // 撃つ対象だと分かるようにする。残り時間が短いと明滅する。
            CoinBasis groundBasis;
            groundBasis.axisU = VGet(1.0f, 0.0f, 0.0f);
            groundBasis.axisV = VGet(0.0f, 0.0f, 1.0f);
            groundBasis.normal = VGet(0.0f, 1.0f, 0.0f);
            // 誘爆が予約された置きコインは、導火線のように速く明滅し、
            // 起爆範囲の輪が内側へ縮んでいくことで爆発が近いと分かる。
            const float blink =
                coin.isDetonationPending
                    ? 0.55f + 0.45f * std::sin(coin.ageSeconds * 70.0f)
                    : coin.placedTimer < 2.0f
                    ? 0.45f + 0.55f * pulse
                    : 0.75f + 0.25f * pulse;
            AddCoinBody(coinBuffer, coin.position, groundBasis,
                        coinRadiusScale, MakeCoinPalette(true, pulse));
            const float explosionRadius = std::max(
                0.0f, tuningConfig_->GetValues()
                          .coin.placedExplosionRadius);
            const float fuseRate =
                coin.isDetonationPending
                    ? std::clamp(coin.detonationDelaySeconds / 0.6f, 0.0f,
                                 1.0f)
                    : 1.0f;
            const float ringRadius = explosionRadius * fuseRate;
            AddAnnulus(overlayBuffer, coin.position, groundBasis,
                       std::max(0.0f, ringRadius - 0.06f), ringRadius, 0.0f,
                       kCoinSegments,
                       ScaleColor(coin.isDetonationPending
                                      ? MakeColor(255, 140, 60)
                                      : goldGlow,
                                  0.30f * blink),
                       ScaleColor(paleGlow, 0.18f * blink));
            AddAnnulus(overlayBuffer, coin.position, groundBasis,
                       0.42f + 0.10f * pulse, 0.50f + 0.10f * pulse, 0.0f,
                       kCoinSegments,
                       ScaleColor(paleGlow, 0.65f * blink),
                       ScaleColor(goldGlow, 0.40f * blink));
            AddRibbonSegment(
                overlayBuffer, coin.position,
                VAdd(coin.position, VGet(0.0f, 1.1f, 0.0f)), 0.045f,
                0.020f, cameraPosition,
                ScaleColor(goldGlow, 0.35f * blink),
                ScaleColor(paleGlow, 0.10f * blink));
            continue;
        }

        // 残像：履歴を古い順にたどり、帯と薄い円盤の影を重ねる。
        const int trailSize = static_cast<int>(coin.trailPoints.size());
        const int trailStart =
            (coin.nextTrailPointIndex - coin.trailPointCount + trailSize) %
            trailSize;
        VECTOR previousPosition = coin.position;
        bool hasPreviousPosition = false;
        for (int i = 0; i < coin.trailPointCount; ++i) {
            const Coin::TrailPoint& trailPoint = coin.trailPoints[static_cast<size_t>(
                (trailStart + i) % trailSize)];
            const float rate = coin.trailPointCount > 1
                                   ? static_cast<float>(i) /
                                         (coin.trailPointCount - 1)
                                   : 1.0f;
            if (hasPreviousPosition && trailScale > 0.01f) {
                // 外側の淡い光と内側の芯の二層で、太くても白飛びしない軌跡にする。
                AddRibbonSegment(
                    trailBuffer, previousPosition, trailPoint.position,
                    (0.045f + 0.105f * rate) * trailScale,
                    (0.050f + 0.105f * rate) * trailScale, cameraPosition,
                    ScaleColor(goldGlow, (0.05f + 0.16f * rate) * trailScale),
                    ScaleColor(goldGlow, (0.08f + 0.20f * rate) * trailScale));
                AddRibbonSegment(
                    trailBuffer, previousPosition, trailPoint.position,
                    (0.016f + 0.048f * rate) * trailScale,
                    (0.020f + 0.048f * rate) * trailScale, cameraPosition,
                    ScaleColor(paleGlow, (0.10f + 0.38f * rate) * trailScale),
                    ScaleColor(paleGlow, (0.16f + 0.46f * rate) * trailScale));
            }
            if (i % 3 == 0 && trailScale > 0.01f) {
                const CoinBasis trailBasis = MakeCoinBasis(
                    coin.spinAxis, trailPoint.flipAngle, trailPoint.spinAngle);
                const float ghostScale = 0.72f + 0.24f * rate;
                AddDisc(trailBuffer, trailPoint.position, trailBasis,
                        kCoinRadius * ghostScale * coinRadiusScale, 0.0f, 18,
                        ScaleColor(goldGlow,
                                   (0.05f + 0.10f * rate) * trailScale),
                        ScaleColor(goldGlow,
                                   (0.03f + 0.07f * rate) * trailScale),
                        ScaleColor(paleGlow,
                                   (0.08f + 0.14f * rate) * trailScale),
                        0.0f);
                AddAnnulus(trailBuffer, trailPoint.position, trailBasis,
                           0.25f * ghostScale * coinRadiusScale,
                           0.305f * ghostScale * coinRadiusScale, 0.0f, 18,
                           ScaleColor(paleGlow,
                                      (0.05f + 0.13f * rate) * trailScale),
                           ScaleColor(goldGlow,
                                      (0.04f + 0.10f * rate) * trailScale));
            }
            if (i % 4 == 2 && trailScale > 0.01f) {
                // 履歴の脇へ決定的に火花を散らす。乱数状態は持たない。
                const float sparkPhase = std::sin(i * 12.9898f + coin.ageSeconds * 3.0f);
                const VECTOR sparkPosition = VAdd(
                    trailPoint.position,
                    VGet(sparkPhase * 0.16f, std::cos(i * 7.233f) * 0.13f,
                         std::sin(i * 5.117f) * 0.16f));
                AddSparkle(trailBuffer, sparkPosition, cameraPosition,
                           0.045f + 0.035f * rate,
                           ScaleColor(paleGlow,
                                      (0.18f + 0.30f * rate) * trailScale));
            }
            previousPosition = trailPoint.position;
            hasPreviousPosition = true;
        }
        if (hasPreviousPosition && trailScale > 0.01f) {
            AddRibbonSegment(trailBuffer, previousPosition, coin.position,
                             0.085f * trailScale, 0.055f * trailScale,
                             cameraPosition,
                             ScaleColor(goldGlow, 0.20f * trailScale),
                             ScaleColor(goldGlow, 0.26f * trailScale));
            AddRibbonSegment(trailBuffer, previousPosition, coin.position,
                             0.040f * trailScale, 0.028f * trailScale,
                             cameraPosition,
                             ScaleColor(paleGlow, 0.46f * trailScale),
                             ScaleColor(paleGlow, 0.58f * trailScale));
        }

        if (coin.reflectCandidate != nullptr) {
            // 反射ガイドは細い金色の光跡に抑え、候補へ小さな菱形を置く。
            const VECTOR guideFrom = coin.position;
            const VECTOR guideTo = coin.reflectCandidatePosition;
            DrawLine3D(guideFrom, guideTo,
                       isJust ? GetColor(120, 92, 34) : GetColor(82, 62, 24));
            constexpr int kGuideSegments = 18;
            for (int i = 0; i < kGuideSegments; ++i) {
                const float rate0 = 0.05f + 0.88f * i / kGuideSegments;
                const float rate1 = 0.05f + 0.88f * (i + 1) / kGuideSegments;
                // 光の粒が候補へ流れる破線にする。
                const float flow = rate0 * 6.0f - coin.ageSeconds * 1.6f;
                const float dash = flow - std::floor(flow);
                if (dash > 0.58f) {
                    continue;
                }
                const VECTOR segmentFrom =
                    VAdd(guideFrom, VScale(VSub(guideTo, guideFrom), rate0));
                const VECTOR segmentTo =
                    VAdd(guideFrom, VScale(VSub(guideTo, guideFrom), rate1));
                const float intensity =
                    (isJust ? 0.85f : 0.48f) * (1.0f - 0.55f * rate0);
                AddRibbonSegment(trailBuffer, segmentFrom, segmentTo, 0.016f,
                                 0.011f, cameraPosition,
                                 ScaleColor(isJust ? paleGlow : goldGlow, intensity),
                                 ScaleColor(goldGlow, intensity * 0.75f));
            }
            AddDiamondMarker(overlayBuffer, guideTo, cameraPosition,
                             (isJust ? 0.34f : 0.28f) + 0.035f * pulse,
                             ScaleColor(isJust ? paleGlow : goldGlow,
                                        isJust ? 0.95f : 0.70f));
        }

        // 細い光の柱と接地リングで、遠くてもコインの位置を読めるようにする。
        AddRibbonSegment(
            overlayBuffer, VGet(coin.position.x, 0.05f, coin.position.z),
            coin.position, 0.035f, 0.05f, cameraPosition,
            ScaleColor(goldGlow, isJust ? 0.30f : 0.16f),
            ScaleColor(paleGlow, isJust ? 0.42f : 0.24f));
        {
            CoinBasis groundBasis;
            groundBasis.axisU = VGet(1.0f, 0.0f, 0.0f);
            groundBasis.axisV = VGet(0.0f, 0.0f, 1.0f);
            groundBasis.normal = VGet(0.0f, 1.0f, 0.0f);
            AddAnnulus(overlayBuffer,
                       VGet(coin.position.x, 0.06f, coin.position.z),
                       groundBasis, 0.42f, 0.50f, 0.0f, kCoinSegments,
                       ScaleColor(goldGlow, isJust ? 0.55f : 0.32f),
                       ScaleColor(paleGlow, isJust ? 0.40f : 0.22f));
        }
        AddCoinBody(coinBuffer, coin.position, basis, coinScale, palette);

        if (isJust) {
            // 金色を保ったまま、白熱した輪と広がる波紋できっかけを知らせる。
            AddAnnulus(overlayBuffer, coin.position, basis,
                       0.425f * coinScale, 0.478f * coinScale, 0.0f,
                       kCoinSegments, ScaleColor(paleGlow, 0.55f + 0.40f * pulse),
                       ScaleColor(goldGlow, 0.30f + 0.25f * pulse));
            const float wavePhase =
                coin.ageSeconds * 1.9f - std::floor(coin.ageSeconds * 1.9f);
            const float waveRadius = (0.44f + 0.40f * wavePhase) * coinScale;
            AddAnnulus(overlayBuffer, coin.position, basis, waveRadius,
                       waveRadius + 0.030f, 0.0f, kCoinSegments,
                       ScaleColor(paleGlow, (1.0f - wavePhase) * 0.50f),
                       ScaleColor(goldGlow, (1.0f - wavePhase) * 0.28f));
            for (int i = 0; i < 4; ++i) {
                const float angle = coin.ageSeconds * 3.2f + DX_PI_F * 0.5f * i;
                AddSparkle(overlayBuffer,
                           PointOnCoin(coin.position, basis, 0.50f * coinScale,
                                       angle, 0.0f),
                           cameraPosition, 0.085f + 0.035f * pulse,
                           ScaleColor(paleGlow, 0.75f));
            }
        } else {
            // 予兆リング：頂点へ近づくほどコインへ収束し、過ぎると広がって消える。
            const float apexRate = std::clamp(
                1.0f - coin.velocity.y /
                        std::max(0.5f, tuningConfig_->GetValues()
                                           .coin.upwardSpeed),
                0.0f, 2.0f);
            const float ringRadius =
                apexRate <= 1.0f
                    ? (1.05f - 0.58f * apexRate) * coinRadiusScale
                    : (0.47f + 0.45f * (apexRate - 1.0f)) * coinRadiusScale;
            const float ringAlpha =
                apexRate <= 1.0f ? 0.18f + 0.55f * apexRate
                                 : std::max(0.0f, 0.73f - 0.9f * (apexRate - 1.0f));
            AddAnnulus(overlayBuffer, coin.position, basis, ringRadius,
                       ringRadius + 0.028f * coinRadiusScale, 0.0f,
                       kCoinSegments, ScaleColor(paleGlow, ringAlpha),
                       ScaleColor(goldGlow, ringAlpha * 0.55f));
        }
    }

    // 裏面の模様も描くため、コイン描画中だけ背面カリングを切る。
    SetUseBackCulling(FALSE);
    SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
    trailBuffer.Draw();
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    coinBuffer.Draw();
    SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
    overlayBuffer.Draw();
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetUseBackCulling(TRUE);

#ifdef _DEBUG
    // デバッグ時は判定と数値をそのまま見せる。本番の見た目には含めない。
    for (const Coin& coin : coins_) {
        if (!coin.isAlive) {
            continue;
        }
        const bool isJust =
            std::abs(coin.velocity.y) <=
            std::max(0.05f, tuningConfig_->GetValues()
                                .coin.justVerticalSpeedThreshold);
        const unsigned int debugColor =
            isJust ? GetColor(0, 255, 255) : GetColor(255, 220, 90);
        DrawSphere3D(coin.position, GameParameters::kCoinHitRadius, 12, debugColor,
                     debugColor, FALSE);
        if (coin.reflectCandidate != nullptr) {
            DrawLine3D(coin.position, coin.reflectCandidatePosition, debugColor);
            DrawSphere3D(coin.reflectCandidatePosition, 0.32f, 12, debugColor,
                         debugColor, FALSE);
        }
        const VECTOR screen = ConvWorldPosToScreenPos(coin.position);
        if (screen.z > 0.01f) {
            DrawFormatString(static_cast<int>(screen.x) + 16,
                             static_cast<int>(screen.y) - 30, debugColor,
                             "vy %.2f age %.2f%s", coin.velocity.y, coin.ageSeconds,
                             isJust ? " JUST" : "");
        }
    }
#endif
}


void Player::DrawCoinMarkers() const
{
    // 空中コインの位置を画面マーカーで示す。画面外やカメラ後方では
    // 画面端へ寄せ、コインのある方向だけが分かるようにする。
    if (!HasCoinInAir()) {
        return;
    }
    int screenWidth = 0;
    int screenHeight = 0;
    GetDrawScreenSize(&screenWidth, &screenHeight);
    if (screenWidth <= 0 || screenHeight <= 0 || camera_ == nullptr) {
        return;
    }
    const VECTOR cameraPosition = camera_->GetPosition();
    const VECTOR cameraForward = camera_->GetAimDirection();
    const VECTOR cameraRight =
        VNorm(VCross(VGet(0.0f, 1.0f, 0.0f), cameraForward));
    const VECTOR cameraUp = VNorm(VCross(cameraForward, cameraRight));
    const bool isJustWindow = IsJustWindow();
    const unsigned int markerColor =
        isJustWindow ? GetColor(140, 245, 255) : GetColor(255, 205, 80);
    const float margin = 46.0f;
    for (const Coin& coin : coins_) {
        if (!coin.isAlive || coin.isPlaced) {
            continue;
        }
        const VECTOR toCoin = VSub(coin.position, cameraPosition);
        const float depth = VDot(cameraForward, toCoin);
        float screenX = 0.0f;
        float screenY = 0.0f;
        bool isOnScreen = false;
        if (depth > 0.35f) {
            const VECTOR projected = ConvWorldPosToScreenPos(coin.position);
            screenX = projected.x;
            screenY = projected.y;
            isOnScreen = screenX >= margin &&
                         screenX <= screenWidth - margin &&
                         screenY >= margin &&
                         screenY <= screenHeight - margin;
        }
        if (!isOnScreen) {
            // カメラ基準の左右・上下成分から方向を求め、端へ貼り付ける。
            float directionX = VDot(cameraRight, toCoin);
            float directionY = -VDot(cameraUp, toCoin);
            if (depth <= 0.35f) {
                // 後方にある場合は左右を反転し、振り向く方向を示す。
                directionX = -directionX;
                directionY = std::max(directionY, 0.35f);
            }
            const float length =
                std::sqrt(directionX * directionX + directionY * directionY);
            if (length < 0.0001f) {
                continue;
            }
            directionX /= length;
            directionY /= length;
            const float halfWidth = screenWidth * 0.5f - margin;
            const float halfHeight = screenHeight * 0.5f - margin;
            const float scale = std::min(
                std::abs(directionX) > 0.0001f
                    ? halfWidth / std::abs(directionX)
                    : halfHeight,
                std::abs(directionY) > 0.0001f
                    ? halfHeight / std::abs(directionY)
                    : halfWidth);
            screenX = screenWidth * 0.5f + directionX * scale;
            screenY = screenHeight * 0.5f + directionY * scale;
        }
        const int x = static_cast<int>(screenX);
        const int y = static_cast<int>(screenY);
        const int radius = isJustWindow ? 15 : 12;
        SetDrawBlendMode(DX_BLENDMODE_ADD, isOnScreen ? 190 : 235);
        DrawCircle(x, y, radius, markerColor, FALSE, 2);
        DrawCircle(x, y, 3, markerColor, TRUE);
        // 菱形の四隅でコインらしい形にする。
        DrawLine(x, y - radius - 6, x + 6, y - radius + 2, markerColor, 2);
        DrawLine(x + 6, y - radius + 2, x, y - radius + 10, markerColor, 2);
        DrawLine(x, y - radius + 10, x - 6, y - radius + 2, markerColor, 2);
        DrawLine(x - 6, y - radius + 2, x, y - radius - 6, markerColor, 2);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
}

VECTOR Player::GetModelDrawPosition() const
{
    const PlayerTuning& tuning = tuningConfig_->GetValues().player;
    const VECTOR forward =
        VGet(std::sin(currentYaw_), 0.0f, std::cos(currentYaw_));
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    VECTOR drawPosition = position_;
    drawPosition = VAdd(drawPosition, VScale(right, tuning.offset.x));
    drawPosition.y += tuning.offset.y;
    drawPosition = VAdd(drawPosition, VScale(forward, tuning.offset.z));
    drawPosition = VAdd(drawPosition, rootMotionCorrection_);
    return drawPosition;
}

namespace {

int SearchFrameCandidates(int modelHandle,
                          std::initializer_list<const char*> candidates)
{
    if (modelHandle == -1) {
        return -1;
    }
    for (const char* candidate : candidates) {
        if (candidate == nullptr || candidate[0] == '\0') {
            continue;
        }
        const int frameIndex = MV1SearchFrame(modelHandle, candidate);
        if (frameIndex >= 0) {
            return frameIndex;
        }
    }
    return -1;
}

} // namespace

int Player::FindHandFrame(bool isRightHand) const
{
    int& cache = isRightHand ? rightHandFrameIndex_ : leftHandFrameIndex_;
    if (isRightHand &&
        cachedHandBoneName_ != tuningConfig_->GetValues().gun.handBoneName) {
        cachedHandBoneName_ = tuningConfig_->GetValues().gun.handBoneName;
        cache = -2;
    }
    if (cache != -2) {
        return cache;
    }
    const std::string& customName =
        tuningConfig_->GetValues().gun.handBoneName;
    if (isRightHand && !customName.empty()) {
        cache = MV1SearchFrame(baseModelHandle_, customName.c_str());
        if (cache >= 0) {
            return cache;
        }
    }
    cache = isRightHand
        ? SearchFrameCandidates(
              baseModelHandle_,
              {"mixamorig:RightHand", "RightHand", "J_Bip_R_Hand",
               "右手首", "Hand_R", "R_Hand", "Right_Hand", "right_hand",
               "hand_r", "Bip01 R Hand"})
        : SearchFrameCandidates(
              baseModelHandle_,
              {"mixamorig:LeftHand", "LeftHand", "J_Bip_L_Hand",
               "左手首", "Hand_L", "L_Hand", "Left_Hand", "left_hand",
               "hand_l", "Bip01 L Hand"});
    return cache;
}

bool Player::GetHandTransform(bool isRightHand, VECTOR& position,
                              VECTOR& right, VECTOR& up,
                              VECTOR& forward) const
{
    if (baseModelHandle_ == -1 ||
        !tuningConfig_->GetValues().gun.attachToHand) {
        return false;
    }
    const int frameIndex = FindHandFrame(isRightHand);
    if (frameIndex < 0) {
        return false;
    }
    const PlayerTuning& tuning = tuningConfig_->GetValues().player;
    MV1SetPosition(baseModelHandle_, GetModelDrawPosition());
    const float modelScale = tuning.scale * AnimationScaleCorrection();
    MV1SetScale(baseModelHandle_,
                VGet(modelScale, modelScale, modelScale));
    MV1SetRotationXYZ(
        baseModelHandle_,
        VGet(0.0f,
             currentYaw_ + tuning.yawOffsetDegrees * DX_PI_F / 180.0f,
             0.0f));
    const MATRIX matrix =
        MV1GetFrameLocalWorldMatrix(baseModelHandle_, frameIndex);
    position = VGet(matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
    right = NormalizeOr(
        VGet(matrix.m[0][0], matrix.m[0][1], matrix.m[0][2]),
        VGet(1.0f, 0.0f, 0.0f));
    up = NormalizeOr(VGet(matrix.m[1][0], matrix.m[1][1], matrix.m[1][2]),
                     VGet(0.0f, 1.0f, 0.0f));
    forward = NormalizeOr(
        VGet(matrix.m[2][0], matrix.m[2][1], matrix.m[2][2]),
        VGet(0.0f, 0.0f, 1.0f));
    return std::isfinite(position.x) && std::isfinite(position.y) &&
           std::isfinite(position.z);
}

float Player::EstimateModelHeight() const
{
    const PlayerTuning& tuning = tuningConfig_->GetValues().player;
    float height = 1.7f * std::max(0.001f, tuning.scale) / kModelScale;
    if (baseModelHandle_ != -1) {
        if (headFrameIndex_ == -2) {
            headFrameIndex_ = SearchFrameCandidates(
                baseModelHandle_,
                {"mixamorig:Head", "Head", "J_Bip_C_Head", "頭", "head",
                 "Bip01 Head"});
        }
        if (rightShoulderFrameIndex_ == -2) {
            rightShoulderFrameIndex_ = SearchFrameCandidates(
                baseModelHandle_,
                {"mixamorig:RightShoulder", "RightShoulder",
                 "J_Bip_R_Shoulder", "右肩", "Shoulder_R", "R_Shoulder",
                 "right_shoulder", "Bip01 R Clavicle", "RightClavicle",
                 "mixamorig:RightArm", "RightUpperArm", "J_Bip_R_UpperArm",
                 "右腕", "UpperArm_R", "R_UpperArm"});
        }
        // 頭・肩のワールド位置から身長を推定する。
        const auto framePosition = [this](int frameIndex, VECTOR& result) {
            if (frameIndex < 0) {
                return false;
            }
            const PlayerTuning& playerTuning =
                tuningConfig_->GetValues().player;
            MV1SetPosition(baseModelHandle_, GetModelDrawPosition());
            const float modelScale =
                playerTuning.scale * AnimationScaleCorrection();
            MV1SetScale(baseModelHandle_,
                        VGet(modelScale, modelScale, modelScale));
            MV1SetRotationXYZ(
                baseModelHandle_,
                VGet(0.0f,
                     currentYaw_ +
                         playerTuning.yawOffsetDegrees * DX_PI_F / 180.0f,
                     0.0f));
            const MATRIX matrix =
                MV1GetFrameLocalWorldMatrix(baseModelHandle_, frameIndex);
            result = VGet(matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
            return std::isfinite(result.y);
        };
        VECTOR framePos;
        if (framePosition(headFrameIndex_, framePos)) {
            height = framePos.y - position_.y + 0.18f;
        } else if (framePosition(rightShoulderFrameIndex_, framePos)) {
            height = (framePos.y - position_.y) / 0.82f;
        }
    }
    return std::clamp(height, 0.8f, 3.2f);
}

VECTOR Player::GetAimAnchor() const
{
    const CameraTuning& cameraTuning = tuningConfig_->GetValues().camera;
    const float height = EstimateModelHeight();
    float anchorHeight = std::clamp(height * 0.86f, 0.75f, 2.6f);
    if (cameraTuning.aimAutoShoulder &&
        baseModelHandle_ != -1 && rightShoulderFrameIndex_ >= 0) {
        const PlayerTuning& tuning = tuningConfig_->GetValues().player;
        const float modelScale =
            tuning.scale * AnimationScaleCorrection();
        MV1SetPosition(baseModelHandle_, GetModelDrawPosition());
        MV1SetScale(baseModelHandle_,
                    VGet(modelScale, modelScale, modelScale));
        MV1SetRotationXYZ(
            baseModelHandle_,
            VGet(0.0f,
                 currentYaw_ + tuning.yawOffsetDegrees * DX_PI_F / 180.0f,
                 0.0f));
        const MATRIX matrix = MV1GetFrameLocalWorldMatrix(
            baseModelHandle_, rightShoulderFrameIndex_);
        const float shoulderY = matrix.m[3][1];
        if (std::isfinite(shoulderY)) {
            anchorHeight = std::clamp(shoulderY - position_.y + 0.10f,
                                      0.75f, 2.6f);
        }
    }
    return VGet(position_.x,
                position_.y + anchorHeight + cameraTuning.aimHeightOffset,
                position_.z);
}

float Player::GetAimSideOffset() const
{
    const CameraTuning& cameraTuning = tuningConfig_->GetValues().camera;
    const float height = EstimateModelHeight();
    float sideOffset = std::clamp(height * 0.42f, 0.55f, 1.05f);
    if (cameraTuning.aimAutoShoulder &&
        baseModelHandle_ != -1 && rightShoulderFrameIndex_ >= 0) {
        const PlayerTuning& tuning = tuningConfig_->GetValues().player;
        const float modelScale =
            tuning.scale * AnimationScaleCorrection();
        MV1SetPosition(baseModelHandle_, GetModelDrawPosition());
        MV1SetScale(baseModelHandle_,
                    VGet(modelScale, modelScale, modelScale));
        MV1SetRotationXYZ(
            baseModelHandle_,
            VGet(0.0f,
                 currentYaw_ + tuning.yawOffsetDegrees * DX_PI_F / 180.0f,
                 0.0f));
        const MATRIX matrix = MV1GetFrameLocalWorldMatrix(
            baseModelHandle_, rightShoulderFrameIndex_);
        const VECTOR shoulder =
            VGet(matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
        const VECTOR forward =
            VGet(std::sin(currentYaw_), 0.0f, std::cos(currentYaw_));
        const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
        const float shoulderSide =
            std::abs(VDot(VSub(shoulder, position_), right));
        if (std::isfinite(shoulderSide)) {
            sideOffset = std::clamp(shoulderSide + 0.32f, 0.48f, 1.10f);
        }
    }
    sideOffset *= std::max(0.0f, cameraTuning.aimShoulderSideScale);
    return std::clamp(sideOffset + cameraTuning.aimSideOffset, 0.15f, 1.6f);
}

Player::GunTransform Player::GetGunTransform() const
{
    const GunTuning& gunTuning = tuningConfig_->GetValues().gun;
    const auto degreesToRadians = [](float degrees) {
        return degrees * DX_PI_F / 180.0f;
    };
    GunTransform result;
    const VECTOR baseForward =
        VGet(std::sin(currentYaw_), 0.0f, std::cos(currentYaw_));
    const VECTOR baseRight = VGet(baseForward.z, 0.0f, -baseForward.x);
    const VECTOR baseUp = VGet(0.0f, 1.0f, 0.0f);

    VECTOR handPosition;
    VECTOR handRight;
    VECTOR handUp;
    VECTOR handForward;
    result.hasHand = GetHandTransform(true, handPosition, handRight, handUp,
                                      handForward);
    if (result.hasHand) {
        // 手の回転オフセットで、モデルごとの骨軸の違いを吸収する。
        VECTOR right = RotateAroundAxis(
            handRight, handUp,
            degreesToRadians(gunTuning.handRotationDegrees.y));
        VECTOR forward = RotateAroundAxis(
            handForward, handUp,
            degreesToRadians(gunTuning.handRotationDegrees.y));
        VECTOR up = handUp;
        forward = RotateAroundAxis(
            forward, right,
            degreesToRadians(gunTuning.handRotationDegrees.x));
        up = RotateAroundAxis(
            up, right, degreesToRadians(gunTuning.handRotationDegrees.x));
        right = RotateAroundAxis(
            right, forward,
            degreesToRadians(gunTuning.handRotationDegrees.z));
        up = RotateAroundAxis(
            up, forward, degreesToRadians(gunTuning.handRotationDegrees.z));
        result.origin = handPosition;
        result.origin = VAdd(
            result.origin, VScale(right, gunTuning.handOffset.x));
        result.origin = VAdd(result.origin,
                             VScale(up, gunTuning.handOffset.y));
        result.origin = VAdd(
            result.origin, VScale(forward, gunTuning.handOffset.z));
        result.origin = VAdd(
            result.origin, VScale(baseRight, gunTuning.offset.x));
        result.origin.y += gunTuning.offset.y;
        result.origin = VAdd(
            result.origin, VScale(baseForward, gunTuning.offset.z));
        // 銃口は構え・射撃・通常時のすべてで、指先が向く方向へ
        // 必ず一致させる。照準方向へ寄せると手の向きとずれるため、
        // ここでは照準方向を使わない。
        VECTOR fingertipDirection = forward;
        const TuningVector3& fingertipAxis = gunTuning.handFingertipAxis;
        const bool useAxis = std::abs(fingertipAxis.x) > 0.001f ||
                             std::abs(fingertipAxis.y) > 0.001f ||
                             std::abs(fingertipAxis.z) > 0.001f;
        if (useAxis) {
            // エディタで選んだ手ボーン空間の軸を指先方向とする。
            fingertipDirection = NormalizeOr(
                VAdd(VAdd(VScale(right, fingertipAxis.x),
                          VScale(up, fingertipAxis.y)),
                     VScale(forward, fingertipAxis.z)),
                forward);
        } else {
            // 既定は指ボーンの位置から求める。骨軸の向きがリグごとに
            // 違っても、手首から指の付け根への方向は指先方向になる。
            if (rightFingerFrameIndex_ == -2) {
                rightFingerFrameIndex_ = SearchFrameCandidates(
                    baseModelHandle_,
                    {"mixamorig:RightHandMiddle1", "RightHandMiddle1",
                     "J_Bip_R_Middle1", "右中指１", "RightMiddleProximal",
                     "Middle1_R", "mixamorig:RightHandIndex1",
                     "RightHandIndex1", "J_Bip_R_Index1", "右人指１",
                     "RightIndexProximal", "Index1_R"});
            }
            if (rightFingerFrameIndex_ >= 0) {
                // GetHandTransformでモデル変換は設定済み。
                const MATRIX fingerMatrix = MV1GetFrameLocalWorldMatrix(
                    baseModelHandle_, rightFingerFrameIndex_);
                const VECTOR fingerPosition =
                    VGet(fingerMatrix.m[3][0], fingerMatrix.m[3][1],
                         fingerMatrix.m[3][2]);
                const VECTOR toFinger =
                    VSub(fingerPosition, handPosition);
                if (VSize(toFinger) > 0.005f) {
                    fingertipDirection =
                        NormalizeOr(toFinger, forward);
                }
            }
        }
        result.forward = fingertipDirection;
        // 上方向は手の上軸を指先方向へ直交化して決める。平行に
        // 近い場合は手の右軸、それも駄目なら世界の上を使う。
        VECTOR upCandidate = up;
        if (std::abs(VDot(upCandidate, result.forward)) > 0.9f) {
            upCandidate = right;
        }
        if (std::abs(VDot(upCandidate, result.forward)) > 0.9f) {
            upCandidate = baseUp;
        }
        result.right = NormalizeOr(VCross(upCandidate, result.forward),
                                   baseRight);
        result.up = NormalizeOr(VCross(result.forward, result.right),
                                baseUp);
    } else {
        // 手ボーンが無い場合は従来の固定位置へ戻す。
        result.forward = RotateAroundAxis(
            baseForward, baseUp,
            degreesToRadians(gunTuning.rotationDegrees.y));
        result.right = RotateAroundAxis(
            baseRight, baseUp,
            degreesToRadians(gunTuning.rotationDegrees.y));
        result.up = baseUp;
        result.forward = RotateAroundAxis(
            result.forward, result.right,
            degreesToRadians(gunTuning.rotationDegrees.x));
        result.up = RotateAroundAxis(
            result.up, result.right,
            degreesToRadians(gunTuning.rotationDegrees.x));
        result.right = RotateAroundAxis(
            result.right, result.forward,
            degreesToRadians(gunTuning.rotationDegrees.z));
        result.up = RotateAroundAxis(
            result.up, result.forward,
            degreesToRadians(gunTuning.rotationDegrees.z));
        result.origin = VAdd(position_, VGet(0.0f, 1.44f, 0.0f));
        result.origin = VAdd(
            result.origin,
            VScale(baseRight, 0.38f + gunTuning.offset.x));
        result.origin.y += gunTuning.offset.y;
        result.origin = VAdd(
            result.origin,
            VScale(baseForward, 0.38f + gunTuning.offset.z));
    }

    // 直交化してから、反動・コイン投げ・リロードの手続き的な動きを足す。
    result.forward = NormalizeOr(result.forward, baseForward);
    result.right = NormalizeOr(
        VSub(result.right,
             VScale(result.forward, VDot(result.right, result.forward))),
        baseRight);
    result.up = NormalizeOr(VCross(result.forward, result.right), baseUp);

    // 銃の向きの微調整。基準は手の指先方向で、ここで設定した
    // ずれだけを足す。カメラや照準の方向は使わないため、手が
    // 動かなければカメラを回しても銃の向きは変わらない。
    // ヨーは+で銃口が右、ピッチは+で銃口が上、ロールは+で右側が上。
    const float orientationYaw =
        degreesToRadians(gunTuning.orientationYawOffsetDegrees);
    result.forward = RotateAroundAxis(result.forward, result.up,
                                      orientationYaw);
    result.right = RotateAroundAxis(result.right, result.up,
                                    orientationYaw);
    const float orientationPitch =
        degreesToRadians(gunTuning.orientationPitchOffsetDegrees);
    result.forward = RotateAroundAxis(result.forward, result.right,
                                      -orientationPitch);
    result.up = RotateAroundAxis(result.up, result.right,
                                 -orientationPitch);
    const float orientationRoll =
        degreesToRadians(gunTuning.orientationRollOffsetDegrees);
    result.right = RotateAroundAxis(result.right, result.forward,
                                    orientationRoll);
    result.up = RotateAroundAxis(result.up, result.forward,
                                 orientationRoll);
    result.forward = NormalizeOr(result.forward, baseForward);
    result.right = NormalizeOr(
        VSub(result.right,
             VScale(result.forward, VDot(result.right, result.forward))),
        baseRight);
    result.up = NormalizeOr(VCross(result.forward, result.right), baseUp);

    // 反動・コイン投げ・リロードの手続き的な動きは位置だけに付け、
    // 向きは変えない。回転を足すと銃口が指先方向からずれるため。
    if (shootActionTimer_ > 0.0f) {
        const float rate = shootActionTimer_ / 0.14f;
        result.origin = VSub(
            result.origin,
            VScale(result.forward,
                   0.055f * rate *
                       std::max(0.0f, gunTuning.recoilStrength)));
    }
    if (coinThrowActionTimer_ > 0.0f) {
        const float rate = 1.0f - coinThrowActionTimer_ / 0.45f;
        const float swing = std::sin(rate * DX_PI_F);
        result.origin.y -= 0.05f * swing;
    }
    if (IsReloading()) {
        const float swing = std::sin(GetReloadRate() * DX_PI_F);
        result.origin.y -= 0.08f * swing;
        result.origin =
            VSub(result.origin, VScale(result.forward, 0.04f * swing));
    }

    // モデル空間の銃口軸・上軸から、銃口が指先方向を向き上が
    // 上を向く基底を作る。モデルの軸が違ってもここで吸収する。
    const VECTOR muzzleAxis = NormalizeOr(
        VGet(gunTuning.modelMuzzleAxis.x, gunTuning.modelMuzzleAxis.y,
             gunTuning.modelMuzzleAxis.z),
        VGet(0.0f, 0.0f, 1.0f));
    VECTOR modelUp = VGet(gunTuning.modelUpAxis.x, gunTuning.modelUpAxis.y,
                          gunTuning.modelUpAxis.z);
    if (std::abs(VDot(NormalizeOr(modelUp, baseUp), muzzleAxis)) > 0.9f) {
        modelUp = std::abs(muzzleAxis.y) < 0.9f ? baseUp
                                                : VGet(1.0f, 0.0f, 0.0f);
    }
    // ex/ey/ez はモデル空間で右・上・前（銃口）に対応する単位ベクトル。
    const VECTOR ez = muzzleAxis;
    const VECTOR ex = NormalizeOr(VCross(modelUp, ez), VGet(1.0f, 0.0f, 0.0f));
    const VECTOR ey = NormalizeOr(VCross(ez, ex), baseUp);
    const auto modelAxisToWorld = [&result](const VECTOR& axis) {
        // モデル軸ベクトルを右・上・前成分へ分解してワールドへ写す。
        return NormalizeOr(
            VAdd(VAdd(VScale(result.right, axis.x),
                      VScale(result.up, axis.y)),
                 VScale(result.forward, axis.z)),
            result.forward);
    };
    // ex/ey/ez の成分は「モデル軸が右・上・前のどれだけか」ではなく
    // 基底そのものなので、モデルX軸の行き先は基底のX成分を集める。
    result.modelAxisX = NormalizeOr(
        VAdd(VAdd(VScale(result.right, ex.x), VScale(result.up, ey.x)),
             VScale(result.forward, ez.x)),
        result.right);
    result.modelAxisY = NormalizeOr(
        VAdd(VAdd(VScale(result.right, ex.y), VScale(result.up, ey.y)),
             VScale(result.forward, ez.y)),
        result.up);
    result.modelAxisZ = NormalizeOr(
        VAdd(VAdd(VScale(result.right, ex.z), VScale(result.up, ey.z)),
             VScale(result.forward, ez.z)),
        result.forward);

    result.scale = std::max(0.00001f, gunTuning.scale);
    if (gunBounds_.isValid) {
        // 範囲の8頂点を右・上・前（銃口）軸へ射影して実寸を測る。
        float minSide = 1.0e9f, maxSide = -1.0e9f;
        float minUp = 1.0e9f, maxUp = -1.0e9f;
        float minForward = 1.0e9f, maxForward = -1.0e9f;
        for (int corner = 0; corner < 8; ++corner) {
            const VECTOR point = VGet(
                (corner & 1) ? gunBounds_.maximum.x : gunBounds_.minimum.x,
                (corner & 2) ? gunBounds_.maximum.y : gunBounds_.minimum.y,
                (corner & 4) ? gunBounds_.maximum.z : gunBounds_.minimum.z);
            const float side = VDot(point, ex);
            const float upValue = VDot(point, ey);
            const float forwardValue = VDot(point, ez);
            minSide = std::min(minSide, side);
            maxSide = std::max(maxSide, side);
            minUp = std::min(minUp, upValue);
            maxUp = std::max(maxUp, upValue);
            minForward = std::min(minForward, forwardValue);
            maxForward = std::max(maxForward, forwardValue);
        }
        const float length = std::max(0.0001f, maxForward - minForward);
        const float height = std::max(0.0001f, maxUp - minUp);
        if (gunTuning.autoFitToHand) {
            // 全長が目標メートルになるスケールへ、倍率を掛ける。
            result.scale = std::clamp(
                gunTuning.targetLengthMeters / length *
                    std::clamp(gunTuning.scale, 0.00001f, 10.0f),
                0.00001f, 100.0f);
        }
        const float anchorSide = minSide + (maxSide - minSide) *
            std::clamp(gunTuning.gripAnchorRates.x, 0.0f, 1.0f);
        const float anchorUp = minUp + height *
            std::clamp(gunTuning.gripAnchorRates.y, 0.0f, 1.0f);
        const float anchorForward = minForward + length *
            std::clamp(gunTuning.gripAnchorRates.z, 0.0f, 1.0f);
        // 右・上・前成分からモデル空間のグリップ点へ戻す。
        result.modelAnchor = VAdd(
            VAdd(VScale(ex, anchorSide), VScale(ey, anchorUp)),
            VScale(ez, anchorForward));
        result.muzzleForwardDistance =
            std::max(0.0f, (maxForward - anchorForward) * result.scale);
        // 銃口の高さは上端付近（照星の下）として見積もる。
        result.muzzleUpDistance =
            (minUp + height * 0.85f - anchorUp) * result.scale;
    }
    return result;
}

VECTOR Player::GetMuzzlePosition() const
{
    const GunTuning& gunTuning = tuningConfig_->GetValues().gun;
    const GunTransform gun = GetGunTransform();
    VECTOR muzzle = gun.origin;
    muzzle = VAdd(muzzle, VScale(gun.forward, gun.muzzleForwardDistance));
    muzzle = VAdd(muzzle, VScale(gun.up, gun.muzzleUpDistance));
    muzzle = VAdd(muzzle, VScale(gun.right, gunTuning.muzzleOffset.x));
    muzzle = VAdd(muzzle, VScale(gun.up, gunTuning.muzzleOffset.y));
    muzzle = VAdd(muzzle,
                  VScale(gun.forward, gunTuning.muzzleOffset.z));
    return muzzle;
}

void Player::DrawCombatEffects(bool isMonochrome) const
{
    const GunTuning& gunTuning = tuningConfig_->GetValues().gun;
    const GunTransform gunTransform = GetGunTransform();
    const VECTOR forward = gunTransform.forward;
    const VECTOR right = gunTransform.right;
    const VECTOR up = gunTransform.up;
    const VECTOR gunOrigin = gunTransform.origin;
    const VECTOR muzzle = GetMuzzlePosition();
    const auto gunPoint = [&gunOrigin, &forward, &right, &up](
                              float forwardDistance, float height,
                              float sideDistance) {
        VECTOR point = gunOrigin;
        point = VAdd(point, VScale(forward, forwardDistance - 0.38f));
        point = VAdd(point, VScale(up, height - 1.44f));
        point = VAdd(point, VScale(right, sideDistance - 0.38f));
        return point;
    };

    if (gunModelHandle_ != -1) {
        // 設定モデルが読めた場合はそちらを描く。失敗時は下のコード描画になる。
        MATRIX gunMatrix = MGetIdent();
        const float gunScale = gunTransform.scale;
        gunMatrix.m[0][0] = gunTransform.modelAxisX.x * gunScale;
        gunMatrix.m[0][1] = gunTransform.modelAxisX.y * gunScale;
        gunMatrix.m[0][2] = gunTransform.modelAxisX.z * gunScale;
        gunMatrix.m[1][0] = gunTransform.modelAxisY.x * gunScale;
        gunMatrix.m[1][1] = gunTransform.modelAxisY.y * gunScale;
        gunMatrix.m[1][2] = gunTransform.modelAxisY.z * gunScale;
        gunMatrix.m[2][0] = gunTransform.modelAxisZ.x * gunScale;
        gunMatrix.m[2][1] = gunTransform.modelAxisZ.y * gunScale;
        gunMatrix.m[2][2] = gunTransform.modelAxisZ.z * gunScale;
        // グリップ基準点が手の位置（origin）へ来るよう平行移動する。
        const VECTOR anchorWorld = VAdd(
            VAdd(VScale(gunTransform.modelAxisX,
                        gunTransform.modelAnchor.x * gunScale),
                 VScale(gunTransform.modelAxisY,
                        gunTransform.modelAnchor.y * gunScale)),
            VScale(gunTransform.modelAxisZ,
                   gunTransform.modelAnchor.z * gunScale));
        gunMatrix.m[3][0] = gunOrigin.x - anchorWorld.x;
        gunMatrix.m[3][1] = gunOrigin.y - anchorWorld.y;
        gunMatrix.m[3][2] = gunOrigin.z - anchorWorld.z;
        MV1SetMatrix(gunModelHandle_, gunMatrix);
        SceneLighting::ApplyModelShadowFloor(gunModelHandle_,
                                             tuningConfig_->GetValues());
        // 銃もプレイヤー側として、WIPEOUT中はモノクロで描く。
        const SceneLighting::ScopedModelMonochrome monochrome(
            isMonochrome ? gunModelHandle_ : -1);
        (void)monochrome; // 破棄時に元の色へ戻すための保持。
        MV1DrawModel(gunModelHandle_);
        // 金属の環境反射。WIPEOUT中はモノクロの階調を保つため重ねない。
        if (!isMonochrome) {
            SceneLighting::DrawReflectionOverlayModel(gunModelHandle_,
                                                      255);
        }
    } else {

    static PolygonBuffer gunBuffer;
    gunBuffer.Clear();
    const COLOR_U8 gunMetal = MakeColor(52, 58, 72);
    const COLOR_U8 gunDark = MakeColor(30, 34, 44);
    const COLOR_U8 gunAccent = isMonochrome ? MakeColor(196, 196, 196)
                                            : MakeColor(232, 170, 58);

    // 本体、レール、ハンドガード、ストック。
    AddOrientedBox(gunBuffer, gunPoint(0.38f, 1.44f, 0.38f), right, up, forward,
                   0.055f, 0.075f, 0.30f, gunMetal);
    AddOrientedBox(gunBuffer, gunPoint(0.40f, 1.535f, 0.38f), right, up, forward,
                   0.034f, 0.022f, 0.27f, gunDark);
    AddOrientedBox(gunBuffer, gunPoint(0.56f, 1.43f, 0.38f), right, up, forward,
                   0.062f, 0.062f, 0.15f, MakeColor(64, 70, 86));
    AddOrientedBox(gunBuffer, gunPoint(0.04f, 1.41f, 0.38f), right, up, forward,
                   0.048f, 0.090f, 0.13f, gunDark);
    // 側面の金色のラインで、コインと同じ意匠にそろえる。
    AddOrientedBox(gunBuffer, gunPoint(0.42f, 1.46f, 0.439f), right, up, forward,
                   0.006f, 0.016f, 0.24f, gunAccent);
    AddOrientedBox(gunBuffer, gunPoint(0.42f, 1.46f, 0.321f), right, up, forward,
                   0.006f, 0.016f, 0.24f, gunAccent);

    // 傾けたグリップとマガジン、トリガーガード。
    const VECTOR gripUp = NormalizeOr(VAdd(up, VScale(forward, 0.38f)), up);
    const VECTOR gripForward = NormalizeOr(VCross(right, gripUp), forward);
    AddOrientedBox(gunBuffer, gunPoint(0.20f, 1.23f, 0.38f), right, gripUp,
                   gripForward, 0.046f, 0.145f, 0.062f, gunDark);
    const VECTOR magazineUp = NormalizeOr(VAdd(up, VScale(forward, -0.22f)), up);
    const VECTOR magazineForward = NormalizeOr(VCross(right, magazineUp), forward);
    VECTOR magazineCenter = gunPoint(0.43f, 1.23f, 0.38f);
    if (IsReloading()) {
        // マガジンを抜いて入れ直す動きを、部品の移動で見せる。
        const float rate = GetReloadRate();
        const float removeRate =
            rate < 0.35f ? rate / 0.35f
            : rate < 0.55f ? 1.0f
            : rate < 0.88f ? 1.0f - (rate - 0.55f) / 0.33f
                           : 0.0f;
        magazineCenter = VSub(magazineCenter,
                              VScale(up, 0.24f * removeRate));
        magazineCenter = VSub(magazineCenter,
                              VScale(forward, 0.05f * removeRate));
    }
    AddOrientedBox(gunBuffer, magazineCenter, right, magazineUp,
                   magazineForward, 0.040f, 0.130f, 0.056f, gunMetal);
    AddOrientedBox(gunBuffer, gunPoint(0.31f, 1.315f, 0.38f), right, up, forward,
                   0.018f, 0.014f, 0.075f, gunDark);
    AddOrientedBox(gunBuffer, gunPoint(0.375f, 1.345f, 0.38f), right, up, forward,
                   0.018f, 0.045f, 0.014f, gunDark);

    // 照星と照門。先端だけ金色にして狙う方向を掴みやすくする。
    AddOrientedBox(gunBuffer, gunPoint(0.16f, 1.585f, 0.38f), right, up, forward,
                   0.040f, 0.035f, 0.018f, gunDark);
    AddOrientedBox(gunBuffer, gunPoint(0.64f, 1.575f, 0.38f), right, up, forward,
                   0.012f, 0.040f, 0.014f, gunAccent);

    // 銃身とマズルブレーキ。金色の輪を挟んで先端を目立たせる。
    AddForwardPrism(gunBuffer, gunPoint(0.60f, 1.45f, 0.38f),
                    gunPoint(0.74f, 1.45f, 0.38f), right, up, forward, 0.034f, 10,
                    gunMetal, gunDark);
    AddForwardPrism(gunBuffer, gunPoint(0.68f, 1.45f, 0.38f),
                    gunPoint(0.705f, 1.45f, 0.38f), right, up, forward, 0.052f, 10,
                    gunAccent, gunAccent);
    AddForwardPrism(gunBuffer, gunPoint(0.705f, 1.45f, 0.38f),
                    gunPoint(0.78f, 1.45f, 0.38f), right, up, forward, 0.048f, 10,
                    gunDark, gunDark);

    // 部品の大きさも含めて、基準点からスケールする。
    for (int i = 0; i < gunBuffer.vertexCount; ++i) {
        VERTEX3D& vertex = gunBuffer.vertices[static_cast<size_t>(i)];
        vertex.pos = VAdd(gunOrigin,
                          VScale(VSub(vertex.pos, gunOrigin), gunTuning.scale));
    }
    SetUseBackCulling(FALSE);
    gunBuffer.Draw();
    SetUseBackCulling(TRUE);
    // 金属の環境反射。WIPEOUT中はモノクロの階調を保つため重ねない。
    if (!isMonochrome) {
        SceneLighting::DrawReflectionOverlayGeometry(
            gunBuffer.vertices.data(), gunBuffer.vertexCount / 3, true,
            1.0f, 0.6f);
    }
    }

    if (muzzleFlashTimer_ > 0.0f) {
        // 発射直後だけ、交差する炎の菱形で連射のリズムを見せる。
        static PolygonBuffer flashBuffer;
        flashBuffer.Clear();
        const COLOR_U8 flashColor = MakeColor(255, 214, 120);
        const COLOR_U8 flashCore = MakeColor(255, 248, 210);
        const VECTOR flashBase = VAdd(muzzle, VScale(forward, 0.04f));
        const VECTOR flashTip = VAdd(muzzle, VScale(forward, 0.52f));
        const VECTOR flashMiddle = VAdd(muzzle, VScale(forward, 0.16f));
        flashBuffer.AddQuad(flashBase, flashColor,
                            VAdd(flashMiddle, VScale(up, 0.17f)), flashCore,
                            flashTip, ScaleColor(flashColor, 0.25f),
                            VSub(flashMiddle, VScale(up, 0.17f)), flashCore, right);
        flashBuffer.AddQuad(flashBase, flashColor,
                            VAdd(flashMiddle, VScale(right, 0.17f)), flashCore,
                            flashTip, ScaleColor(flashColor, 0.25f),
                            VSub(flashMiddle, VScale(right, 0.17f)), flashCore, up);
        SetUseBackCulling(FALSE);
        SetDrawBlendMode(DX_BLENDMODE_ADD, 225);
        flashBuffer.Draw();
        DrawSphere3D(muzzle, 0.085f, 10, GetColor(255, 240, 180),
                     GetColor(255, 180, 60), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        SetUseBackCulling(TRUE);
    }

    {
        // 連鎖跳弾の光は「外側の淡い光・色の芯・白い中心」の三層で描く。
        // 太くしても中心だけが白く、敵とコインの輪郭が残る。
        // 光点が始点から終点へ流れることで、跳弾の向きも読める。
        static PolygonBuffer tracerBuffer;
        tracerBuffer.Clear();
        const VECTOR tracerCameraPosition =
            camera_ != nullptr ? camera_->GetPosition() : position_;
        const float tracerTrailStrength = std::clamp(
            tuningConfig_->GetValues().shader.vfxTrailStrength, 0.0f, 2.0f);
        for (const Tracer& tracer : tracers_) {
            if (tracer.timer <= 0.0f || tracer.width <= 0.0f ||
                tracer.delaySeconds > 0.0f) {
                continue;
            }
            const float rate = tracer.duration > 0.0f
                                   ? tracer.timer / tracer.duration
                                   : 0.0f;
            // 後半は急速に薄くし、長く画面へ残さない。
            const float fade = rate * rate * (3.0f - 2.0f * rate);
            const COLOR_U8 core = ColorFromPacked(tracer.color);
            AddRibbonSegment(tracerBuffer, tracer.from, tracer.to,
                             tracer.width * 2.1f * fade,
                             tracer.width * 2.1f * fade, tracerCameraPosition,
                             ScaleColor(core, 0.22f * fade),
                             ScaleColor(core, 0.22f * fade));
            AddRibbonSegment(tracerBuffer, tracer.from, tracer.to,
                             tracer.width * fade, tracer.width * fade,
                             tracerCameraPosition,
                             ScaleColor(core, 0.80f * fade),
                             ScaleColor(core, 0.80f * fade));
            AddRibbonSegment(tracerBuffer, tracer.from, tracer.to,
                             tracer.width * 0.38f * fade,
                             tracer.width * 0.38f * fade, tracerCameraPosition,
                             ScaleColor(MakeColor(255, 252, 238), fade),
                             ScaleColor(MakeColor(255, 252, 238), fade));
            // 流れる光点。発生直後は始点側、消える頃には終点側へ寄る。
            const float pulseRate = 1.0f - rate;
            const int pulseCount = tracerTrailStrength <= 0.05f ? 1 : 4;
            for (int i = 0; i < pulseCount; ++i) {
                const float centerRate =
                    pulseRate * 0.85f + static_cast<float>(i) * 0.07f;
                if (centerRate > 1.0f) {
                    continue;
                }
                const float halfLength = 0.035f;
                const VECTOR segmentFrom = VAdd(
                    tracer.from,
                    VScale(VSub(tracer.to, tracer.from),
                           std::max(0.0f, centerRate - halfLength)));
                const VECTOR segmentTo = VAdd(
                    tracer.from,
                    VScale(VSub(tracer.to, tracer.from),
                           std::min(1.0f, centerRate + halfLength)));
                AddRibbonSegment(
                    tracerBuffer, segmentFrom, segmentTo,
                    tracer.width * 0.85f * fade, tracer.width * 0.85f * fade,
                    tracerCameraPosition,
                    ScaleColor(MakeColor(255, 252, 238), 0.65f * fade),
                    ScaleColor(MakeColor(255, 252, 238), 0.65f * fade));
            }
        }
        SetUseBackCulling(FALSE);
        SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
        tracerBuffer.Draw();
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        SetUseBackCulling(TRUE);
    }
    for (const Tracer& tracer : tracers_) {
        if (tracer.timer <= 0.0f || tracer.width > 0.0f ||
            tracer.delaySeconds > 0.0f) {
            continue;
        }
        const float rate = tracer.duration > 0.0f
                               ? tracer.timer / tracer.duration
                               : 0.0f;
        SetDrawBlendMode(DX_BLENDMODE_ADD,
                         static_cast<int>(200.0f * rate));
        DrawLine3D(tracer.from, tracer.to, tracer.color);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    {
        // 衝撃波と閃光と光る粒は1つの頂点バッファへ集めて描く。
        // 粒ごとに描画状態を切り替えないため、数が増えても負荷が読みやすい。
        static PolygonBuffer vfxBuffer;
        vfxBuffer.Clear();
        const VECTOR vfxCameraPosition =
            camera_ != nullptr ? camera_->GetPosition() : position_;
        const int ringSegments =
            tuningConfig_->GetValues().shader.quality <= 0 ? 24
            : tuningConfig_->GetValues().shader.quality >= 2 ? 56
                                                              : 40;
        const float trailStrength = std::clamp(
            tuningConfig_->GetValues().shader.vfxTrailStrength, 0.0f, 2.0f);

        // 衝撃波リング。線ではなく帯で描き、広がりながら薄くする。
        for (const ShockwaveRing& ring : shockwaves_) {
            if (ring.timer <= 0.0f || ring.duration <= 0.0f ||
                ring.delaySeconds > 0.0f) {
                continue;
            }
            const float rate = ring.timer / ring.duration;
            // 最初に速く広がり、後半はゆっくり止まる。
            const float radius = ring.maxRadius * (1.0f - rate * rate * rate);
            const float fade = rate * rate;
            const COLOR_U8 ringColor =
                ScaleColor(ColorFromPacked(ring.color), 0.85f * fade);
            if (ring.isFacingCamera) {
                VECTOR right;
                VECTOR up;
                VECTOR viewDirection;
                CameraFacingBasis(ring.position, vfxCameraPosition, right, up,
                                  viewDirection);
                AddRingBand(vfxBuffer, ring.position, right, up, viewDirection,
                            radius, ring.thickness * (0.6f + 0.4f * rate),
                            ringColor, ringSegments);
            } else {
                AddRingBand(vfxBuffer, ring.position, VGet(1.0f, 0.0f, 0.0f),
                            VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 1.0f, 0.0f),
                            radius, ring.thickness * (0.6f + 0.4f * rate),
                            ringColor, ringSegments);
            }
        }

        // 命中点の閃光。中心の円盤と棘で一瞬だけ弾ける。
        for (const HitFlash& flash : hitFlashes_) {
            if (flash.timer <= 0.0f || flash.duration <= 0.0f ||
                flash.delaySeconds > 0.0f) {
                continue;
            }
            const float rate = flash.timer / flash.duration;
            AddHitFlashShape(vfxBuffer, flash.position, vfxCameraPosition,
                             flash.radius, rate, flash.seed, flash.spikeCount,
                             ColorFromPacked(flash.color));
        }

        // 光る粒。火花は小さな十字、伸びる火花は速度方向の帯、
        // 光る破片は回転する細長い菱形として描く。
        for (const Particle& particle : particles_) {
            if (particle.timer <= 0.0f) {
                continue;
            }
            const float rate = particle.duration > 0.0f
                                   ? particle.timer / particle.duration
                                   : 0.0f;
            const COLOR_U8 particleColor = ColorFromPacked(particle.color);
            if (particle.kind == ParticleKind::Streak) {
                const float speed = VSize(particle.velocity);
                const float tailLength =
                    std::clamp(speed * 0.045f, 0.08f, 0.55f) * rate *
                    (0.55f + 0.65f * trailStrength);
                const VECTOR tail = speed > 0.001f
                                        ? VSub(particle.position,
                                               VScale(particle.velocity,
                                                      tailLength / speed))
                                        : particle.position;
                AddRibbonSegment(
                    vfxBuffer, tail, particle.position, particle.size * 0.25f,
                    particle.size * (0.8f + 0.35f * trailStrength),
                    vfxCameraPosition,
                    ScaleColor(particleColor,
                               0.05f * rate * (0.6f + 0.6f * trailStrength)),
                    ScaleColor(MixColor(particleColor,
                                        MakeColor(255, 252, 240), 0.45f),
                               0.90f * rate));
            } else if (particle.kind == ParticleKind::Shard) {
                VECTOR right;
                VECTOR up;
                VECTOR viewDirection;
                CameraFacingBasis(particle.position, vfxCameraPosition, right,
                                  up, viewDirection);
                const float angle =
                    particle.seed + (particle.duration - particle.timer) * 9.0f;
                const VECTOR longAxis =
                    VAdd(VScale(right, std::cos(angle)),
                         VScale(up, std::sin(angle)));
                const VECTOR shortAxis =
                    VAdd(VScale(right, -std::sin(angle)),
                         VScale(up, std::cos(angle)));
                const float longSize = particle.size * 2.6f;
                const float shortSize = particle.size * 0.55f;
                const COLOR_U8 shardColor = ScaleColor(
                    MixColor(particleColor, MakeColor(255, 252, 240), 0.30f),
                    0.85f * rate);
                vfxBuffer.AddQuad(
                    VAdd(particle.position, VScale(longAxis, longSize)),
                    VAdd(particle.position, VScale(shortAxis, shortSize)),
                    VSub(particle.position, VScale(longAxis, longSize)),
                    VSub(particle.position, VScale(shortAxis, shortSize)),
                    viewDirection, shardColor);
            } else if (particle.kind == ParticleKind::Spark) {
                AddSparkle(vfxBuffer, particle.position, vfxCameraPosition,
                           particle.size * (0.6f + 0.4f * rate),
                           ScaleColor(particleColor, 0.85f * rate));
            }
        }
        SetUseBackCulling(FALSE);
        SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
        vfxBuffer.Draw();
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        SetUseBackCulling(TRUE);
    }

    // 煙・暗い破片・塵は加算にしない。視界を塞がないよう薄く短く描く。
    for (const Particle& particle : particles_) {
        if (particle.timer <= 0.0f) {
            continue;
        }
        const float rate = particle.duration > 0.0f
                               ? particle.timer / particle.duration
                               : 0.0f;
        if (particle.kind == ParticleKind::Smoke) {
            SetDrawBlendMode(DX_BLENDMODE_ALPHA,
                             static_cast<int>(46.0f * rate));
            DrawSphere3D(particle.position,
                         particle.size * (1.45f - 0.45f * rate), 8,
                         particle.color, particle.color, TRUE);
        } else if (particle.kind == ParticleKind::Debris) {
            SetDrawBlendMode(DX_BLENDMODE_ALPHA,
                             static_cast<int>(235.0f * rate));
            DrawSphere3D(particle.position, particle.size, 5, particle.color,
                         particle.color, TRUE);
        } else if (particle.kind == ParticleKind::Dust) {
            SetDrawBlendMode(DX_BLENDMODE_ADD,
                             static_cast<int>(48.0f * rate));
            DrawSphere3D(particle.position, particle.size, 5, particle.color,
                         particle.color, TRUE);
        } else {
            continue;
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    int screenWidth = 0;
    int screenHeight = 0;
    GetDrawScreenSize(&screenWidth, &screenHeight);
    const VECTOR cameraPosition =
        camera_ != nullptr ? camera_->GetPosition() : position_;
    const VECTOR cameraForward =
        camera_ != nullptr ? camera_->GetForwardVector()
                           : VGet(0.0f, 0.0f, 1.0f);
    const float cameraForwardLength = VSize(cameraForward);
    const VECTOR cameraForwardUnit =
        cameraForwardLength > 0.000001f
            ? VScale(cameraForward, 1.0f / cameraForwardLength)
            : VGet(0.0f, 0.0f, 1.0f);
    for (const DamageNumber& number : damageNumbers_) {
        if (number.timer <= 0.0f) {
            continue;
        }
        const float depth =
            VDot(cameraForwardUnit, VSub(number.position, cameraPosition));
        const VECTOR screen = ConvWorldPosToScreenPos(number.position);
        if (!ScreenProjection::IsVisible(depth, screen.x, screen.y,
                                         screenWidth, screenHeight)) {
            continue;
        }
        char text[16];
        std::snprintf(text, sizeof(text), "%d%s", number.value,
                      number.isJust ? "!" : "");
        const int textWidth = static_cast<int>(std::strlen(text)) * 9;
        const int textX = static_cast<int>(screen.x) - textWidth / 2;
        const int textY = static_cast<int>(screen.y) - 10;
        const unsigned int color = number.isKill ? GetColor(255, 116, 72)
                                   : number.isJust ? GetColor(255, 244, 190)
                                                   : GetColor(255, 232, 175);
        // 影と縁取りを先に描き、明るい背景でも数字を読めるようにする。
        const int alpha = static_cast<int>(
            255.0f * std::clamp(number.timer / 0.25f, 0.0f, 1.0f));
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
        const unsigned int shadowColor = GetColor(24, 14, 6);
        DrawFormatString(textX + 2, textY + 3, shadowColor, "%s", text);
        constexpr int kOutlineOffsets[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1},
                                               {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for (const auto& offset : kOutlineOffsets) {
            DrawFormatString(textX + offset[0], textY + offset[1], shadowColor,
                             "%s", text);
        }
        DrawFormatString(textX, textY, color, "%s", text);
        if (number.isJust) {
            // ジャストだけ金色の下線を添え、通常命中と見分ける。
            DrawLine(textX - 2, textY + 18, textX + textWidth + 2, textY + 18,
                     GetColor(255, 205, 80));
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
}
