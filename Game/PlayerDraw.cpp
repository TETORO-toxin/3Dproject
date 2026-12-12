/// @file PlayerDraw.cpp
/// @brief プレイヤーモデル、銃、コイン、弾道と命中演出の描画。

#include "Player.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../Sys/TuningConfig.h"
#include "CameraRig.h"
#include "GameParameters.h"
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
int CalculateDrawAlpha(const VECTOR& playerPosition, const CameraRig* camera)
{
    if (camera == nullptr) {
        return 255;
    }
    const VECTOR cameraPosition = camera->GetPosition();
    const float offsetX = cameraPosition.x - playerPosition.x;
    const float offsetY = cameraPosition.y - playerPosition.y;
    const float offsetZ = cameraPosition.z - playerPosition.z;

    constexpr float kHalfWidth = 0.34f;
    constexpr float kHeight = 1.7f;
    const bool isInsideModel = std::abs(offsetX) <= kHalfWidth * 0.9f &&
                               std::abs(offsetZ) <= kHalfWidth * 0.9f &&
                               offsetY >= 0.0f && offsetY <= kHeight * 1.05f;
    if (isInsideModel) {
        return 0;
    }

    const float distance = VSize(VSub(cameraPosition, playerPosition));
    constexpr float kFadeStartDistance = 2.0f;
    constexpr float kFadeEndDistance = 0.6f;
    if (distance >= kFadeStartDistance) {
        return 255;
    }
    const float ratio = std::clamp(
        (distance - kFadeEndDistance) / (kFadeStartDistance - kFadeEndDistance),
        0.0f, 1.0f);
    return static_cast<int>(255.0f * ratio + 0.5f);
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

void Player::Draw() const
{
    const PlayerTuning& tuning = tuningConfig_->GetValues().player;
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, CalculateDrawAlpha(position_, camera_));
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
        MV1SetPosition(baseModelHandle_, drawPosition);
        MV1SetScale(baseModelHandle_,
                    VGet(tuning.scale, tuning.scale, tuning.scale));
        // 既定ではモデルの正面がヨー角と180度ずれているため180度を足す。
        MV1SetRotationXYZ(
            baseModelHandle_,
            VGet(pitch,
                 currentYaw_ + tuning.yawOffsetDegrees * DX_PI_F / 180.0f,
                 0.0f));
        // 髪・スカート等の薄い板ポリゴンは両面表示が前提のため、
        // キャラクター描画中だけ裏面カリングを切る。
        SetUseBackCulling(FALSE);
        MV1DrawModel(baseModelHandle_);
        SetUseBackCulling(TRUE);
    } else {
        DrawPlaceholder(position_);
    }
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

    for (const Coin& coin : coins_) {
        if (!coin.isAlive) {
            continue;
        }
        const bool isJust =
            std::abs(coin.velocity.y) <=
            GameParameters::kJustCoinVerticalSpeedThreshold;
        const float pulse =
            0.5f + 0.5f * std::sin(coin.ageSeconds * 26.0f);
        const float coinScale =
            (isJust ? 1.10f + 0.05f * pulse : 1.0f) * coinRadiusScale;
        const CoinBasis basis =
            MakeCoinBasis(coin.spinAxis, coin.flipAngle, coin.spinAngle);
        const CoinPalette palette = MakeCoinPalette(isJust, pulse);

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
            if (hasPreviousPosition) {
                AddRibbonSegment(
                    trailBuffer, previousPosition, trailPoint.position,
                    0.010f + 0.034f * rate, 0.014f + 0.034f * rate,
                    cameraPosition, ScaleColor(goldGlow, 0.04f + 0.20f * rate),
                    ScaleColor(goldGlow, 0.08f + 0.26f * rate));
            }
            if (i % 3 == 0) {
                const CoinBasis trailBasis = MakeCoinBasis(
                    coin.spinAxis, trailPoint.flipAngle, trailPoint.spinAngle);
                const float ghostScale = 0.72f + 0.24f * rate;
                AddDisc(trailBuffer, trailPoint.position, trailBasis,
                        kCoinRadius * ghostScale * coinRadiusScale, 0.0f, 18,
                        ScaleColor(goldGlow, 0.05f + 0.10f * rate),
                        ScaleColor(goldGlow, 0.03f + 0.07f * rate),
                        ScaleColor(paleGlow, 0.08f + 0.14f * rate), 0.0f);
                AddAnnulus(trailBuffer, trailPoint.position, trailBasis,
                           0.25f * ghostScale * coinRadiusScale,
                           0.305f * ghostScale * coinRadiusScale, 0.0f, 18,
                           ScaleColor(paleGlow, 0.05f + 0.13f * rate),
                           ScaleColor(goldGlow, 0.04f + 0.10f * rate));
            }
            if (i % 4 == 2) {
                // 履歴の脇へ決定的に火花を散らす。乱数状態は持たない。
                const float sparkPhase = std::sin(i * 12.9898f + coin.ageSeconds * 3.0f);
                const VECTOR sparkPosition = VAdd(
                    trailPoint.position,
                    VGet(sparkPhase * 0.16f, std::cos(i * 7.233f) * 0.13f,
                         std::sin(i * 5.117f) * 0.16f));
                AddSparkle(trailBuffer, sparkPosition, cameraPosition,
                           0.045f + 0.035f * rate,
                           ScaleColor(paleGlow, 0.18f + 0.30f * rate));
            }
            previousPosition = trailPoint.position;
            hasPreviousPosition = true;
        }
        if (hasPreviousPosition) {
            AddRibbonSegment(trailBuffer, previousPosition, coin.position, 0.044f,
                             0.030f, cameraPosition, ScaleColor(goldGlow, 0.34f),
                             ScaleColor(paleGlow, 0.42f));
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
            // 通常時も背景から浮くよう、ごく薄い金色の輪だけ添える。
            AddAnnulus(overlayBuffer, coin.position, basis,
                       0.372f * coinRadiusScale, 0.398f * coinRadiusScale, 0.0f,
                       kCoinSegments, ScaleColor(goldGlow, 0.13f),
                       ScaleColor(goldGlow, 0.05f));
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
            GameParameters::kJustCoinVerticalSpeedThreshold;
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

void Player::DrawCombatEffects() const
{
    const GunTuning& gunTuning = tuningConfig_->GetValues().gun;
    const VECTOR baseForward =
        VGet(std::sin(currentYaw_), 0.0f, std::cos(currentYaw_));
    const VECTOR baseRight = VGet(baseForward.z, 0.0f, -baseForward.x);
    const VECTOR baseUp = VGet(0.0f, 1.0f, 0.0f);
    const auto degreesToRadians = [](float degrees) {
        return degrees * DX_PI_F / 180.0f;
    };
    // 回転オフセットはヨー、ピッチ、ロールの順に銃の軸へ適用する。
    VECTOR forward = RotateAroundAxis(
        baseForward, baseUp, degreesToRadians(gunTuning.rotationDegrees.y));
    VECTOR right = RotateAroundAxis(
        baseRight, baseUp, degreesToRadians(gunTuning.rotationDegrees.y));
    VECTOR up = baseUp;
    forward = RotateAroundAxis(forward, right,
                               degreesToRadians(gunTuning.rotationDegrees.x));
    up = RotateAroundAxis(up, right,
                          degreesToRadians(gunTuning.rotationDegrees.x));
    right = RotateAroundAxis(right, forward,
                             degreesToRadians(gunTuning.rotationDegrees.z));
    up = RotateAroundAxis(up, forward,
                          degreesToRadians(gunTuning.rotationDegrees.z));
    const VECTOR muzzle = GetMuzzlePosition();
    // 基準位置（右0.38m、前0.38m、高さ1.44m）はエディタのScene表示と
    // マズル位置の基準と揃える。設定オフセットはここへ加算する。
    VECTOR gunOrigin = VAdd(position_, VGet(0.0f, 1.44f, 0.0f));
    gunOrigin = VAdd(
        gunOrigin, VScale(baseRight, 0.38f + gunTuning.offset.x));
    gunOrigin.y += gunTuning.offset.y;
    gunOrigin = VAdd(
        gunOrigin, VScale(baseForward, 0.38f + gunTuning.offset.z));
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
        MV1SetPosition(gunModelHandle_, gunOrigin);
        MV1SetScale(gunModelHandle_,
                    VGet(gunTuning.scale, gunTuning.scale, gunTuning.scale));
        MV1SetRotationXYZ(
            gunModelHandle_,
            VGet(degreesToRadians(gunTuning.rotationDegrees.x),
                 currentYaw_ + degreesToRadians(gunTuning.rotationDegrees.y),
                 degreesToRadians(gunTuning.rotationDegrees.z)));
        MV1DrawModel(gunModelHandle_);
    } else {

    static PolygonBuffer gunBuffer;
    gunBuffer.Clear();
    const COLOR_U8 gunMetal = MakeColor(52, 58, 72);
    const COLOR_U8 gunDark = MakeColor(30, 34, 44);
    const COLOR_U8 gunAccent = MakeColor(232, 170, 58);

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
    AddOrientedBox(gunBuffer, gunPoint(0.43f, 1.23f, 0.38f), right, magazineUp,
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

    for (const Tracer& tracer : tracers_) {
        if (tracer.timer <= 0.0f) {
            continue;
        }
        const float rate = tracer.duration > 0.0f
                               ? tracer.timer / tracer.duration
                               : 0.0f;
        SetDrawBlendMode(DX_BLENDMODE_ADD,
                         static_cast<int>(230.0f * rate));
        DrawLine3D(tracer.from, tracer.to, tracer.color);
        DrawSphere3D(tracer.to, 0.10f, 8, tracer.color, tracer.color, TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    for (const Particle& particle : particles_) {
        if (particle.timer <= 0.0f) {
            continue;
        }
        const float rate = particle.duration > 0.0f
                               ? particle.timer / particle.duration
                               : 0.0f;
        SetDrawBlendMode(DX_BLENDMODE_ADD, static_cast<int>(220.0f * rate));
        DrawSphere3D(particle.position, particle.size, 6, particle.color,
                     particle.color, TRUE);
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
        if (!ScreenProjection::IsVisible(depth, screen.x, screen.y, screen.z,
                                         screenWidth, screenHeight, 24.0f,
                                         24.0f, 24.0f)) {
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
