/// @file Arena.cpp
/// @brief 非常灯に照らされた工業アリーナの手続き描画と簡易衝突の実装。
/// @details シェーダーは使わず、頂点色のグラデーションと加算ポリゴンで
///          煤けた空・霧・非常灯の反射や光柱を疑似表現する。実機ビルドで未確認の
///          シェーダー経路に依存せず、既存の DrawPolygon3D だけで完結させるため。

#include "Arena.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "../Sys/TuningConfig.h"

namespace {

/// @brief 柱・遮蔽物1つ分の当たり判定と見た目。
struct Obstacle {
    float centerX;
    float centerZ;
    float halfWidth;
    float halfDepth;
    float height;
    bool isPillar;
};

const TuningConfig* g_tuningConfig = nullptr;

/// @brief 設定から柱・遮蔽物一覧を作る。変更が無ければキャッシュを使う。
const std::vector<Obstacle>& Obstacles()
{
    static std::vector<Obstacle> cached;
    static std::vector<ObstacleTuning> cachedPillars;
    static std::vector<ObstacleTuning> cachedCovers;
    static bool hasCache = false;
    const TuningValues defaults;
    const ArenaTuning& arena =
        g_tuningConfig != nullptr ? g_tuningConfig->GetValues().arena
                                  : defaults.arena;
    const auto same = [](const std::vector<ObstacleTuning>& left,
                         const std::vector<ObstacleTuning>& right) {
        if (left.size() != right.size()) {
            return false;
        }
        for (size_t i = 0; i < left.size(); ++i) {
            if (left[i].x != right[i].x || left[i].z != right[i].z ||
                left[i].halfWidth != right[i].halfWidth ||
                left[i].halfDepth != right[i].halfDepth ||
                left[i].height != right[i].height) {
                return false;
            }
        }
        return true;
    };
    if (!hasCache || !same(cachedPillars, arena.pillars) ||
        !same(cachedCovers, arena.covers)) {
        cached.clear();
        for (const ObstacleTuning& pillar : arena.pillars) {
            cached.push_back({pillar.x, pillar.z, pillar.halfWidth,
                              pillar.halfDepth, pillar.height, true});
        }
        for (const ObstacleTuning& cover : arena.covers) {
            cached.push_back({cover.x, cover.z, cover.halfWidth,
                              cover.halfDepth, cover.height, false});
        }
        cachedPillars = arena.pillars;
        cachedCovers = arena.covers;
        hasCache = true;
    }
    return cached;
}

/// @brief 設定色へ光の色と強さを掛ける。
COLOR_U8 TintColor(const TuningColor& color, const TuningColor& light,
                   float intensity);

constexpr float kWallHeight = 6.0f;
constexpr float kWallThickness = 1.0f;

/// @brief 工業アリーナで使う色。非常灯の赤、端末のティール、金、錆と煤の暖灰色に絞る。
struct Palette {
    COLOR_U8 cyan;
    COLOR_U8 magenta;
    COLOR_U8 gold;
    COLOR_U8 floorDark;
    COLOR_U8 floorLight;
    COLOR_U8 concrete;
    COLOR_U8 concreteDark;
    COLOR_U8 wall;
    COLOR_U8 wallPanel;
    COLOR_U8 metalDark;
    COLOR_U8 tower;
    COLOR_U8 towerFar;
};

/// @brief 決定的な疑似乱数。窓や塵の配置を毎フレーム同じに保つために使う。
float Hash01(std::uint32_t seed)
{
    std::uint32_t value = seed + 0x9E3779B9u;
    value = (value ^ (value >> 16)) * 0x85EBCA6Bu;
    value = (value ^ (value >> 13)) * 0xC2B2AE35u;
    value ^= value >> 16;
    return static_cast<float>(value & 0x00FFFFFFu) / 16777215.0f;
}

float HashRange(std::uint32_t seed, float minimum, float maximum)
{
    return minimum + (maximum - minimum) * Hash01(seed);
}

COLOR_U8 MakeColor(int red, int green, int blue)
{
    return GetColorU8(std::clamp(red, 0, 255), std::clamp(green, 0, 255),
                      std::clamp(blue, 0, 255), 255);
}

/// @brief 色の明るさを倍率で変える。加算描画では黒へ寄せるほど透明に見える。
COLOR_U8 TintColor(const TuningColor& color, const TuningColor& light,
                   float intensity)
{
    return MakeColor(
        static_cast<int>(color.red * (light.red / 255.0f) * intensity),
        static_cast<int>(color.green * (light.green / 255.0f) * intensity),
        static_cast<int>(color.blue * (light.blue / 255.0f) * intensity));
}

COLOR_U8 OffsetColor(const COLOR_U8& color, int red, int green, int blue)
{
    return MakeColor(color.r + red, color.g + green, color.b + blue);
}

COLOR_U8 ScaleColor(const COLOR_U8& color, float scale)
{
    return MakeColor(static_cast<int>(color.r * scale),
                     static_cast<int>(color.g * scale),
                     static_cast<int>(color.b * scale));
}

COLOR_U8 MixColor(const COLOR_U8& first, const COLOR_U8& second, float rate)
{
    const float clamped = std::clamp(rate, 0.0f, 1.0f);
    return MakeColor(
        static_cast<int>(first.r + (second.r - first.r) * clamped),
        static_cast<int>(first.g + (second.g - first.g) * clamped),
        static_cast<int>(first.b + (second.b - first.b) * clamped));
}

/// @brief 頂点ごとに色を持つ三角形を追加する。グラデーション表現の基礎。
void AddTriangleGradient(std::vector<VERTEX3D>& geometry,
                         const VECTOR& position0, const COLOR_U8& color0,
                         const VECTOR& position1, const COLOR_U8& color1,
                         const VECTOR& position2, const COLOR_U8& color2,
                         const VECTOR& normal)
{
    VERTEX3D vertex{};
    vertex.norm = normal;
    vertex.spc = GetColorU8(0, 0, 0, 0);
    vertex.u = vertex.v = vertex.su = vertex.sv = 0.0f;
    vertex.pos = position0;
    vertex.dif = color0;
    geometry.push_back(vertex);
    vertex.pos = position1;
    vertex.dif = color1;
    geometry.push_back(vertex);
    vertex.pos = position2;
    vertex.dif = color2;
    geometry.push_back(vertex);
}

/// @brief 三角形1枚分の頂点をジオメトリへ追加する。
void AddTriangle(std::vector<VERTEX3D>& geometry,
                 const VECTOR& position0,
                 const VECTOR& position1,
                 const VECTOR& position2,
                 const VECTOR& normal,
                 const COLOR_U8& diffuseColor)
{
    AddTriangleGradient(geometry, position0, diffuseColor, position1,
                        diffuseColor, position2, diffuseColor, normal);
}

/// @brief 周回順に並んだ4頂点の四角形を追加する。
void AddQuadGradient(std::vector<VERTEX3D>& geometry,
                     const VECTOR& position0, const COLOR_U8& color0,
                     const VECTOR& position1, const COLOR_U8& color1,
                     const VECTOR& position2, const COLOR_U8& color2,
                     const VECTOR& position3, const COLOR_U8& color3,
                     const VECTOR& normal)
{
    AddTriangleGradient(geometry, position0, color0, position1, color1,
                        position2, color2, normal);
    AddTriangleGradient(geometry, position0, color0, position2, color2,
                        position3, color3, normal);
}

void AddQuad(std::vector<VERTEX3D>& geometry,
             const VECTOR& position0, const VECTOR& position1,
             const VECTOR& position2, const VECTOR& position3,
             const VECTOR& normal, const COLOR_U8& color)
{
    AddQuadGradient(geometry, position0, color, position1, color, position2,
                    color, position3, color, normal);
}

/// @brief 外側から見える箱を追加する。
/// @details ライティングを使わないため、面ごとに明るさを変えて立体感を出す。
///          上面を最も明るく、奥向きの面ほど暗くする。
void AddBox(std::vector<VERTEX3D>& geometry,
            const VECTOR& minimum,
            const VECTOR& maximum,
            const COLOR_U8& diffuseColor)
{
    const VECTOR p000 = VGet(minimum.x, minimum.y, minimum.z);
    const VECTOR p001 = VGet(minimum.x, minimum.y, maximum.z);
    const VECTOR p010 = VGet(minimum.x, maximum.y, minimum.z);
    const VECTOR p011 = VGet(minimum.x, maximum.y, maximum.z);
    const VECTOR p100 = VGet(maximum.x, minimum.y, minimum.z);
    const VECTOR p101 = VGet(maximum.x, minimum.y, maximum.z);
    const VECTOR p110 = VGet(maximum.x, maximum.y, minimum.z);
    const VECTOR p111 = VGet(maximum.x, maximum.y, maximum.z);

    const COLOR_U8 plusX = ScaleColor(diffuseColor, 0.84f);
    const COLOR_U8 minusX = ScaleColor(diffuseColor, 0.64f);
    const COLOR_U8 top = diffuseColor;
    const COLOR_U8 bottom = ScaleColor(diffuseColor, 0.40f);
    const COLOR_U8 plusZ = ScaleColor(diffuseColor, 0.94f);
    const COLOR_U8 minusZ = ScaleColor(diffuseColor, 0.72f);

    AddTriangle(geometry, p100, p110, p111, VGet(1.0f, 0.0f, 0.0f), plusX);
    AddTriangle(geometry, p100, p111, p101, VGet(1.0f, 0.0f, 0.0f), plusX);
    AddTriangle(geometry, p000, p011, p010, VGet(-1.0f, 0.0f, 0.0f), minusX);
    AddTriangle(geometry, p000, p001, p011, VGet(-1.0f, 0.0f, 0.0f), minusX);
    AddTriangle(geometry, p010, p111, p110, VGet(0.0f, 1.0f, 0.0f), top);
    AddTriangle(geometry, p010, p011, p111, VGet(0.0f, 1.0f, 0.0f), top);
    AddTriangle(geometry, p000, p101, p001, VGet(0.0f, -1.0f, 0.0f), bottom);
    AddTriangle(geometry, p000, p100, p101, VGet(0.0f, -1.0f, 0.0f), bottom);
    AddTriangle(geometry, p001, p111, p011, VGet(0.0f, 0.0f, 1.0f), plusZ);
    AddTriangle(geometry, p001, p101, p111, VGet(0.0f, 0.0f, 1.0f), plusZ);
    AddTriangle(geometry, p000, p110, p100, VGet(0.0f, 0.0f, -1.0f), minusZ);
    AddTriangle(geometry, p000, p010, p110, VGet(0.0f, 0.0f, -1.0f), minusZ);
}

/// @brief 角を落とした柱状の造形を追加する。単なる箱に見せないための面取り。
void AddChamferedPrism(std::vector<VERTEX3D>& geometry,
                       float centerX, float centerZ,
                       float halfWidth, float halfDepth,
                       float baseY, float topY, float chamfer,
                       const COLOR_U8& color)
{
    const float cut = std::min(chamfer, std::min(halfWidth, halfDepth) * 0.9f);
    const float offsets[8][2] = {
        {halfWidth - cut, -halfDepth}, {halfWidth, -halfDepth + cut},
        {halfWidth, halfDepth - cut},  {halfWidth - cut, halfDepth},
        {-halfWidth + cut, halfDepth}, {-halfWidth, halfDepth - cut},
        {-halfWidth, -halfDepth + cut}, {-halfWidth + cut, -halfDepth},
    };
    // 面の向きに応じた明暗。斜め面が中間の明るさになり、面取りが読み取れる。
    constexpr float kFaceShades[8] = {0.72f, 0.84f, 0.90f, 0.94f,
                                      0.80f, 0.64f, 0.58f, 0.66f};
    for (int i = 0; i < 8; ++i) {
        const int next = (i + 1) % 8;
        const VECTOR bottom0 =
            VGet(centerX + offsets[i][0], baseY, centerZ + offsets[i][1]);
        const VECTOR bottom1 =
            VGet(centerX + offsets[next][0], baseY, centerZ + offsets[next][1]);
        const VECTOR top0 =
            VGet(centerX + offsets[i][0], topY, centerZ + offsets[i][1]);
        const VECTOR top1 =
            VGet(centerX + offsets[next][0], topY, centerZ + offsets[next][1]);
        VECTOR normal = VGet((offsets[i][0] + offsets[next][0]) * 0.5f, 0.0f,
                             (offsets[i][1] + offsets[next][1]) * 0.5f);
        const float length = VSize(normal);
        if (length > 0.001f) {
            normal = VScale(normal, 1.0f / length);
        }
        // 足元を少し暗くし、地面への接地感を出す。
        const COLOR_U8 faceColor = ScaleColor(color, kFaceShades[i]);
        AddQuadGradient(geometry, bottom0, ScaleColor(faceColor, 0.78f),
                        bottom1, ScaleColor(faceColor, 0.78f), top1, faceColor,
                        top0, faceColor, normal);
        // 上面は中心からの扇形で閉じる。
        AddTriangle(geometry, VGet(centerX, topY, centerZ), top0, top1,
                    VGet(0.0f, 1.0f, 0.0f), color);
    }
}

/// @brief 床に寝かせた四角形を追加する。中心と半分の大きさで指定する。
void AddFlatQuad(std::vector<VERTEX3D>& geometry,
                 float centerX, float centerZ,
                 float halfWidth, float halfDepth, float y,
                 const COLOR_U8& color)
{
    AddQuad(geometry, VGet(centerX - halfWidth, y, centerZ - halfDepth),
            VGet(centerX + halfWidth, y, centerZ - halfDepth),
            VGet(centerX + halfWidth, y, centerZ + halfDepth),
            VGet(centerX - halfWidth, y, centerZ + halfDepth),
            VGet(0.0f, 1.0f, 0.0f), color);
}

/// @brief 回転した床の四角形。汚れや擦れ跡など、格子に沿わない跡に使う。
void AddRotatedFlatQuad(std::vector<VERTEX3D>& geometry,
                        float centerX, float centerZ,
                        float halfLength, float halfWidth, float yaw, float y,
                        const COLOR_U8& color)
{
    const float cosYaw = std::cos(yaw);
    const float sinYaw = std::sin(yaw);
    const auto corner = [&](float along, float side) {
        return VGet(centerX + cosYaw * along - sinYaw * side, y,
                    centerZ + sinYaw * along + cosYaw * side);
    };
    AddQuad(geometry, corner(-halfLength, -halfWidth),
            corner(halfLength, -halfWidth), corner(halfLength, halfWidth),
            corner(-halfLength, halfWidth), VGet(0.0f, 1.0f, 0.0f), color);
}

/// @brief 床の線分を幅のある帯として描く。始点から終点へ色を減衰できる。
void AddFlatSegment(std::vector<VERTEX3D>& geometry,
                    const VECTOR& from, const VECTOR& to, float halfWidth,
                    const COLOR_U8& fromColor, const COLOR_U8& toColor)
{
    VECTOR direction = VSub(to, from);
    direction.y = 0.0f;
    const float length = VSize(direction);
    if (length < 0.001f) {
        return;
    }
    direction = VScale(direction, 1.0f / length);
    const VECTOR side = VGet(-direction.z * halfWidth, 0.0f,
                             direction.x * halfWidth);
    AddQuadGradient(geometry, VSub(from, side), fromColor, VAdd(from, side),
                    fromColor, VAdd(to, side), toColor, VSub(to, side),
                    toColor, VGet(0.0f, 1.0f, 0.0f));
}

/// @brief 床の円盤。中心から縁へ色を落とすと光の溜まりに見える。
void AddFlatDisc(std::vector<VERTEX3D>& geometry,
                 float centerX, float y, float centerZ, float radius,
                 const COLOR_U8& centerColor, const COLOR_U8& edgeColor,
                 int segments)
{
    for (int i = 0; i < segments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / segments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / segments;
        AddTriangleGradient(
            geometry, VGet(centerX, y, centerZ), centerColor,
            VGet(centerX + std::cos(angle0) * radius, y,
                 centerZ + std::sin(angle0) * radius),
            edgeColor,
            VGet(centerX + std::cos(angle1) * radius, y,
                 centerZ + std::sin(angle1) * radius),
            edgeColor, VGet(0.0f, 1.0f, 0.0f));
    }
}

/// @brief 床の輪。dashSegments を指定すると破線になる。
void AddFlatRing(std::vector<VERTEX3D>& geometry,
                 float centerX, float y, float centerZ,
                 float innerRadius, float outerRadius,
                 const COLOR_U8& innerColor, const COLOR_U8& outerColor,
                 int segments, int dashSegments = 0, float rotation = 0.0f)
{
    for (int i = 0; i < segments; ++i) {
        if (dashSegments > 0 && (i / dashSegments) % 2 == 1) {
            continue;
        }
        const float angle0 = rotation + DX_PI_F * 2.0f * i / segments;
        const float angle1 = rotation + DX_PI_F * 2.0f * (i + 1) / segments;
        const auto point = [&](float angle, float radius) {
            return VGet(centerX + std::cos(angle) * radius, y,
                        centerZ + std::sin(angle) * radius);
        };
        AddQuadGradient(geometry, point(angle0, innerRadius), innerColor,
                        point(angle1, innerRadius), innerColor,
                        point(angle1, outerRadius), outerColor,
                        point(angle0, outerRadius), outerColor,
                        VGet(0.0f, 1.0f, 0.0f));
    }
}

/// @brief 壁面など、右方向と上方向で張る四角形。
void AddFaceQuad(std::vector<VERTEX3D>& geometry,
                 const VECTOR& center, const VECTOR& right, const VECTOR& up,
                 float halfWidth, float halfHeight, const COLOR_U8& color)
{
    const VECTOR side = VScale(right, halfWidth);
    const VECTOR vertical = VScale(up, halfHeight);
    AddQuad(geometry, VSub(VSub(center, side), vertical),
            VSub(VAdd(center, side), vertical),
            VAdd(VAdd(center, side), vertical),
            VAdd(VSub(center, side), vertical), VCross(right, up), color);
}

/// @brief 下端から上端へ色が変わる壁面の四角形。光の滲みに使う。
void AddFaceQuadGradient(std::vector<VERTEX3D>& geometry,
                         const VECTOR& center, const VECTOR& right,
                         const VECTOR& up, float halfWidth, float halfHeight,
                         const COLOR_U8& bottomColor, const COLOR_U8& topColor)
{
    const VECTOR side = VScale(right, halfWidth);
    const VECTOR vertical = VScale(up, halfHeight);
    AddQuadGradient(geometry, VSub(VSub(center, side), vertical), bottomColor,
                    VSub(VAdd(center, side), vertical), bottomColor,
                    VAdd(VAdd(center, side), vertical), topColor,
                    VAdd(VSub(center, side), vertical), topColor,
                    VCross(right, up));
}

/// @brief 任意方向の線分を帯として描く。斜めの支柱や看板の線に使う。
void AddSegmentQuad(std::vector<VERTEX3D>& geometry,
                    const VECTOR& from, const VECTOR& to,
                    const VECTOR& widthDirection, float halfWidth,
                    const COLOR_U8& fromColor, const COLOR_U8& toColor)
{
    const VECTOR side = VScale(widthDirection, halfWidth);
    VECTOR normal = VCross(VSub(to, from), widthDirection);
    const float length = VSize(normal);
    if (length > 0.001f) {
        normal = VScale(normal, 1.0f / length);
    }
    AddQuadGradient(geometry, VSub(from, side), fromColor, VAdd(from, side),
                    fromColor, VAdd(to, side), toColor, VSub(to, side),
                    toColor, normal);
}

/// @brief 交差する2枚の帯で作る光の柱。上へ行くほど細く暗くなる。
void AddLightBeam(std::vector<VERTEX3D>& geometry,
                  float centerX, float centerZ,
                  float baseY, float topY,
                  float baseHalfWidth, float topHalfWidth,
                  const COLOR_U8& color)
{
    // 減衰をなめらかに見せるため、下・中・上の3段に分ける。
    constexpr int kSteps = 3;
    for (int step = 0; step < kSteps; ++step) {
        const float rate0 = static_cast<float>(step) / kSteps;
        const float rate1 = static_cast<float>(step + 1) / kSteps;
        const float y0 = baseY + (topY - baseY) * rate0;
        const float y1 = baseY + (topY - baseY) * rate1;
        const float width0 = baseHalfWidth + (topHalfWidth - baseHalfWidth) * rate0;
        const float width1 = baseHalfWidth + (topHalfWidth - baseHalfWidth) * rate1;
        const COLOR_U8 color0 = ScaleColor(color, (1.0f - rate0) * (1.0f - rate0));
        const COLOR_U8 color1 = ScaleColor(color, (1.0f - rate1) * (1.0f - rate1));
        for (int plane = 0; plane < 2; ++plane) {
            const float angle = DX_PI_F * 0.25f + plane * DX_PI_F * 0.5f;
            const VECTOR side = VGet(std::cos(angle), 0.0f, std::sin(angle));
            AddQuadGradient(
                geometry,
                VGet(centerX - side.x * width0, y0, centerZ - side.z * width0),
                color0,
                VGet(centerX + side.x * width0, y0, centerZ + side.z * width0),
                color0,
                VGet(centerX + side.x * width1, y1, centerZ + side.z * width1),
                color1,
                VGet(centerX - side.x * width1, y1, centerZ - side.z * width1),
                color1, VGet(-side.z, 0.0f, side.x));
        }
    }
}

/// @brief 危険表示風のストライプ。壁や柱の足元へ交互の色帯を並べる。
void AddHazardStripes(std::vector<VERTEX3D>& geometry,
                      const VECTOR& start, const VECTOR& right,
                      float length, float baseY, float height,
                      const COLOR_U8& brightColor, const COLOR_U8& darkColor)
{
    constexpr float kStripeWidth = 0.42f;
    const int count = static_cast<int>(length / kStripeWidth);
    for (int i = 0; i < count; ++i) {
        const float along = (i + 0.5f) * kStripeWidth;
        const VECTOR center = VAdd(start, VScale(right, along));
        AddFaceQuad(geometry, VGet(center.x, baseY + height * 0.5f, center.z),
                    right, VGet(0.0f, 1.0f, 0.0f), kStripeWidth * 0.5f,
                    height * 0.5f, (i % 2 == 0) ? brightColor : darkColor);
    }
}

/// @brief 配管を多角柱で描く。面ごとの明暗と継ぎ手のフランジで円筒らしく見せる。
void AddPipe(std::vector<VERTEX3D>& geometry, const VECTOR& from,
             const VECTOR& to, float radius, const COLOR_U8& color,
             bool withFlanges = true)
{
    VECTOR axis = VSub(to, from);
    const float length = VSize(axis);
    if (length < 0.01f || radius <= 0.0f) {
        return;
    }
    axis = VScale(axis, 1.0f / length);
    VECTOR side = VCross(axis, VGet(0.0f, 1.0f, 0.0f));
    if (VSize(side) < 0.01f) {
        side = VCross(axis, VGet(1.0f, 0.0f, 0.0f));
    }
    side = VScale(side, 1.0f / VSize(side));
    const VECTOR up = VCross(side, axis);
    constexpr int kSides = 10;
    const auto rimPoint = [&](const VECTOR& center, float angle, float scale) {
        return VAdd(center, VAdd(VScale(side, std::cos(angle) * radius * scale),
                                 VScale(up, std::sin(angle) * radius * scale)));
    };
    for (int i = 0; i < kSides; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / kSides;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / kSides;
        const float shade = 0.58f + 0.42f * std::max(
            0.0f, std::sin((angle0 + angle1) * 0.5f) * 0.7f +
                      std::cos((angle0 + angle1) * 0.5f) * 0.3f);
        const COLOR_U8 faceColor = ScaleColor(color, shade);
        VECTOR normal = VAdd(VScale(side, std::cos((angle0 + angle1) * 0.5f)),
                             VScale(up, std::sin((angle0 + angle1) * 0.5f)));
        AddQuad(geometry, rimPoint(from, angle0, 1.0f),
                rimPoint(from, angle1, 1.0f), rimPoint(to, angle1, 1.0f),
                rimPoint(to, angle0, 1.0f), normal, faceColor);
    }
    if (withFlanges && length > radius * 4.0f) {
        // 両端の継ぎ手。短く太い輪とボルトの示唆で、ただの棒に見せない。
        const float flangeLength = radius * 0.85f;
        AddPipe(geometry, from, VAdd(from, VScale(axis, flangeLength)),
                radius * 1.38f, ScaleColor(color, 0.72f), false);
        AddPipe(geometry, VSub(to, VScale(axis, flangeLength)), to,
                radius * 1.38f, ScaleColor(color, 0.72f), false);
        for (int end = 0; end < 2; ++end) {
            const VECTOR center = end == 0
                ? VAdd(from, VScale(axis, flangeLength * 0.5f))
                : VSub(to, VScale(axis, flangeLength * 0.5f));
            for (int bolt = 0; bolt < 6; ++bolt) {
                const float angle = DX_PI_F * 2.0f * bolt / 6.0f;
                const VECTOR boltCenter = rimPoint(center, angle, 1.38f);
                AddFaceQuad(geometry, boltCenter, side, up, radius * 0.16f,
                            radius * 0.16f, ScaleColor(color, 1.35f));
            }
        }
    }
}

/// @brief 配管の曲がり角を八面体で埋める。継ぎ目が開いて見えないようにする。
void AddPipeJoint(std::vector<VERTEX3D>& geometry, const VECTOR& center,
                  float radius, const COLOR_U8& color)
{
    const VECTOR points[6] = {
        VAdd(center, VGet(radius, 0.0f, 0.0f)),
        VAdd(center, VGet(-radius, 0.0f, 0.0f)),
        VAdd(center, VGet(0.0f, radius, 0.0f)),
        VAdd(center, VGet(0.0f, -radius, 0.0f)),
        VAdd(center, VGet(0.0f, 0.0f, radius)),
        VAdd(center, VGet(0.0f, 0.0f, -radius)),
    };
    constexpr int kFaces[8][3] = {
        {2, 0, 4}, {2, 4, 1}, {2, 1, 5}, {2, 5, 0},
        {3, 4, 0}, {3, 1, 4}, {3, 5, 1}, {3, 0, 5},
    };
    for (int i = 0; i < 8; ++i) {
        AddTriangle(geometry, points[kFaces[i][0]], points[kFaces[i][1]],
                    points[kFaces[i][2]], VGet(0.0f, 1.0f, 0.0f),
                    ScaleColor(color, 0.72f + 0.05f * i));
    }
}

/// @brief 垂れ下がるケーブル。交差する帯で、どの方向からも線として読めるようにする。
void AddCable(std::vector<VERTEX3D>& geometry, const VECTOR& from,
              const VECTOR& to, float sag, float halfWidth,
              const COLOR_U8& color)
{
    constexpr int kSegments = 12;
    VECTOR previous = from;
    for (int i = 1; i <= kSegments; ++i) {
        const float rate = static_cast<float>(i) / kSegments;
        VECTOR point = VAdd(VScale(from, 1.0f - rate), VScale(to, rate));
        point.y -= sag * 4.0f * rate * (1.0f - rate);
        VECTOR widthDirection = VCross(VSub(point, previous),
                                       VGet(0.0f, 1.0f, 0.0f));
        if (VSize(widthDirection) < 0.001f) {
            widthDirection = VGet(1.0f, 0.0f, 0.0f);
        }
        widthDirection = VScale(widthDirection, 1.0f / VSize(widthDirection));
        AddSegmentQuad(geometry, previous, point, widthDirection, halfWidth,
                       color, color);
        AddSegmentQuad(geometry, previous, point, VGet(0.0f, 1.0f, 0.0f),
                       halfWidth, ScaleColor(color, 0.75f),
                       ScaleColor(color, 0.75f));
        previous = point;
    }
}

/// @brief 壁面の格子・換気口。窪み、枠、斜めの羽根で作る。
void AddGrateFace(std::vector<VERTEX3D>& geometry, const VECTOR& center,
                  const VECTOR& right, const VECTOR& normal,
                  float halfWidth, float halfHeight, const Palette& palette)
{
    const VECTOR up = VGet(0.0f, 1.0f, 0.0f);
    AddFaceQuad(geometry, center, right, up, halfWidth, halfHeight,
                MakeColor(12, 10, 9));
    const COLOR_U8 frame = ScaleColor(palette.metalDark, 1.55f);
    const float border = 0.07f;
    AddFaceQuad(geometry, VAdd(center, VAdd(VGet(0.0f, halfHeight, 0.0f),
                                            VScale(normal, 0.03f))),
                right, up, halfWidth, border, frame);
    AddFaceQuad(geometry, VAdd(center, VAdd(VGet(0.0f, -halfHeight, 0.0f),
                                            VScale(normal, 0.03f))),
                right, up, halfWidth, border, frame);
    AddFaceQuad(geometry, VAdd(center, VAdd(VScale(right, -halfWidth),
                                            VScale(normal, 0.03f))),
                right, up, border, halfHeight, frame);
    AddFaceQuad(geometry, VAdd(center, VAdd(VScale(right, halfWidth),
                                            VScale(normal, 0.03f))),
                right, up, border, halfHeight, frame);
    const int slats = std::max(3, static_cast<int>(halfHeight * 7.0f));
    for (int i = 0; i < slats; ++i) {
        const float y = -halfHeight + (i + 0.5f) * (halfHeight * 2.0f / slats);
        const VECTOR slatCenter = VAdd(
            center, VAdd(VGet(0.0f, y, 0.0f), VScale(normal, 0.045f)));
        AddSegmentQuad(geometry,
                       VAdd(slatCenter, VScale(right, -halfWidth * 0.92f)),
                       VAdd(slatCenter, VScale(right, halfWidth * 0.92f)),
                       VAdd(up, VScale(normal, 0.65f)), 0.035f,
                       ScaleColor(palette.metalDark, 1.9f),
                       ScaleColor(palette.metalDark, 1.25f));
    }
}

/// @brief パネル四辺のリベット。金属板が留められている感じを出す。
void AddRivetsFace(std::vector<VERTEX3D>& geometry, const VECTOR& center,
                   const VECTOR& right, const VECTOR& normal,
                   float halfWidth, float halfHeight, const COLOR_U8& color)
{
    const VECTOR up = VGet(0.0f, 1.0f, 0.0f);
    const auto rivet = [&](float along, float vertical) {
        const VECTOR point = VAdd(
            center, VAdd(VScale(right, along),
                         VAdd(VGet(0.0f, vertical, 0.0f),
                              VScale(normal, 0.035f))));
        AddFaceQuad(geometry, point, right, up, 0.045f, 0.045f, color);
        AddFaceQuad(geometry, VAdd(point, VScale(normal, 0.012f)), right, up,
                    0.02f, 0.02f, ScaleColor(color, 1.45f));
    };
    const int across = std::max(2, static_cast<int>(halfWidth * 1.6f));
    const int down = std::max(2, static_cast<int>(halfHeight * 1.6f));
    for (int i = 0; i <= across; ++i) {
        const float along = -halfWidth + halfWidth * 2.0f * i / across;
        rivet(along, halfHeight);
        rivet(along, -halfHeight);
    }
    for (int i = 1; i < down; ++i) {
        const float vertical = -halfHeight + halfHeight * 2.0f * i / down;
        rivet(-halfWidth, vertical);
        rivet(halfWidth, vertical);
    }
}

/// @brief 錆や煤の垂れ跡。上端が濃く、下へ行くほど消える。
void AddRustStreak(std::vector<VERTEX3D>& glow, const VECTOR& topCenter,
                   const VECTOR& right, float halfWidth, float length,
                   float strength)
{
    const COLOR_U8 top = ScaleColor(MakeColor(150, 62, 28), strength);
    AddFaceQuadGradient(glow,
                        VSub(topCenter, VGet(0.0f, length * 0.5f, 0.0f)),
                        right, VGet(0.0f, 1.0f, 0.0f), halfWidth,
                        length * 0.5f, MakeColor(0, 0, 0), top);
    AddFaceQuadGradient(glow,
                        VSub(topCenter, VGet(0.0f, length * 0.32f, 0.0f)),
                        right, VGet(0.0f, 1.0f, 0.0f), halfWidth * 0.42f,
                        length * 0.32f, MakeColor(0, 0, 0),
                        ScaleColor(top, 0.8f));
}

/// @brief 警告標識。板、枠、三角の警告記号、山形で作る。文字には頼らない。
void AddWarningSign(std::vector<VERTEX3D>& opaque,
                    std::vector<VERTEX3D>& glow, const VECTOR& center,
                    const VECTOR& right, const VECTOR& normal, float scale,
                    float flicker, const Palette& palette)
{
    const VECTOR up = VGet(0.0f, 1.0f, 0.0f);
    AddFaceQuad(opaque, center, right, up, 0.78f * scale, 0.58f * scale,
                MakeColor(24, 18, 15));
    AddRivetsFace(opaque, VAdd(center, VScale(normal, 0.02f)), right, normal,
                  0.68f * scale, 0.48f * scale, MakeColor(150, 128, 105));
    const VECTOR face = VAdd(center, VScale(normal, 0.045f));
    const COLOR_U8 border = ScaleColor(palette.magenta, 0.85f * flicker);
    AddFaceQuad(glow, VAdd(face, VGet(0.0f, 0.5f * scale, 0.0f)), right, up,
                0.7f * scale, 0.035f * scale, border);
    AddFaceQuad(glow, VAdd(face, VGet(0.0f, -0.5f * scale, 0.0f)), right, up,
                0.7f * scale, 0.035f * scale, border);
    AddFaceQuad(glow, VAdd(face, VScale(right, -0.7f * scale)), right, up,
                0.035f * scale, 0.5f * scale, border);
    AddFaceQuad(glow, VAdd(face, VScale(right, 0.7f * scale)), right, up,
                0.035f * scale, 0.5f * scale, border);
    const VECTOR triangleCenter =
        VAdd(face, VAdd(VScale(right, -0.34f * scale),
                        VGet(0.0f, 0.08f * scale, 0.0f)));
    const COLOR_U8 warning = ScaleColor(MakeColor(255, 176, 48), flicker);
    AddTriangle(glow, VAdd(triangleCenter, VGet(0.0f, 0.34f * scale, 0.0f)),
                VAdd(triangleCenter,
                     VAdd(VScale(right, 0.3f * scale),
                          VGet(0.0f, -0.24f * scale, 0.0f))),
                VAdd(triangleCenter,
                     VAdd(VScale(right, -0.3f * scale),
                          VGet(0.0f, -0.24f * scale, 0.0f))),
                normal, ScaleColor(warning, 0.32f));
    AddSegmentQuad(glow,
                   VAdd(triangleCenter, VGet(0.0f, 0.18f * scale, 0.0f)),
                   VAdd(triangleCenter, VGet(0.0f, -0.08f * scale, 0.0f)),
                   right, 0.035f * scale, warning, warning);
    AddFaceQuad(glow, VAdd(triangleCenter, VGet(0.0f, -0.17f * scale, 0.0f)),
                right, up, 0.04f * scale, 0.04f * scale, warning);
    for (int row = 0; row < 3; ++row) {
        const float y = (0.28f - row * 0.24f) * scale;
        const float width = (0.34f - row * 0.07f) * scale;
        AddFaceQuad(glow,
                    VAdd(face, VAdd(VScale(right, 0.34f * scale),
                                    VGet(0.0f, y, 0.0f))),
                    right, up, width, 0.045f * scale,
                    ScaleColor(row == 0 ? palette.magenta : palette.gold,
                               0.75f * flicker));
    }
}

/// @brief バルブのハンドル。輪、スポーク、軸で作る。
void AddValveWheel(std::vector<VERTEX3D>& geometry, const VECTOR& center,
                   const VECTOR& right, const VECTOR& normal, float radius,
                   const COLOR_U8& color)
{
    const VECTOR up = VGet(0.0f, 1.0f, 0.0f);
    constexpr int kSegments = 18;
    for (int i = 0; i < kSegments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / kSegments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / kSegments;
        const auto point = [&](float angle, float scale) {
            return VAdd(center, VAdd(VScale(right, std::cos(angle) * radius * scale),
                                     VGet(0.0f, std::sin(angle) * radius * scale, 0.0f)));
        };
        AddQuad(geometry, point(angle0, 0.86f), point(angle1, 0.86f),
                point(angle1, 1.0f), point(angle0, 1.0f), normal, color);
    }
    for (int spoke = 0; spoke < 3; ++spoke) {
        const float angle = DX_PI_F * spoke / 3.0f;
        const VECTOR direction = VAdd(VScale(right, std::cos(angle)),
                                      VGet(0.0f, std::sin(angle), 0.0f));
        AddSegmentQuad(geometry, VSub(center, VScale(direction, radius * 0.88f)),
                       VAdd(center, VScale(direction, radius * 0.88f)),
                       VCross(direction, normal), radius * 0.07f, color, color);
    }
    AddPipe(geometry, VSub(center, VScale(normal, radius * 0.55f)), center,
            radius * 0.18f, ScaleColor(color, 0.7f), false);
}

/// @brief 蒸気の噴き出し。上昇しながら広がって消える淡い塊を重ねる。
void AddSteamVent(std::vector<VERTEX3D>& glow, const VECTOR& base,
                  float elapsedSeconds, std::uint32_t seed, float scale)
{
    constexpr int kPuffs = 8;
    for (int i = 0; i < kPuffs; ++i) {
        const float cycle = std::fmod(
            Hash01(seed + static_cast<std::uint32_t>(i) * 7u) +
                elapsedSeconds * HashRange(seed + 100u + i, 0.10f, 0.17f),
            1.0f);
        const float fade = std::sin(cycle * DX_PI_F);
        const float radius = (0.35f + cycle * 1.25f) * scale;
        const VECTOR center = VGet(
            base.x + std::sin(elapsedSeconds * 0.7f + i * 1.9f) * cycle * 0.7f,
            base.y + cycle * 3.4f * scale,
            base.z + std::cos(elapsedSeconds * 0.6f + i * 1.3f) * cycle * 0.5f);
        const COLOR_U8 steam = ScaleColor(MakeColor(190, 175, 165),
                                          0.10f * fade);
        AddFlatDisc(glow, center.x, center.y, center.z, radius, steam,
                    MakeColor(0, 0, 0), 18);
        AddFaceQuad(glow, center, VGet(1.0f, 0.0f, 0.0f),
                    VGet(0.0f, 1.0f, 0.0f), radius * 0.8f, radius * 0.55f,
                    ScaleColor(steam, 0.55f));
        AddFaceQuad(glow, center, VGet(0.0f, 0.0f, 1.0f),
                    VGet(0.0f, 1.0f, 0.0f), radius * 0.8f, radius * 0.55f,
                    ScaleColor(steam, 0.55f));
    }
}

/// @brief 空・星・月を組み立てる。霧の影響を受けない距離に置くため別バッファ。
void BuildSky(float elapsedSeconds, const Palette& palette,
              std::vector<VERTEX3D>& opaque, std::vector<VERTEX3D>& glow)
{
    constexpr float kSkyRadius = 235.0f;
    constexpr int kSegments = 40;
    // 地平線の街明かりから天頂の深い青へ落とす帯の高さと色。
    constexpr float kBandHeights[6] = {-14.0f, 4.0f, 18.0f, 42.0f, 82.0f, 160.0f};
    const COLOR_U8 bandColors[6] = {
        MakeColor(58, 30, 24), MakeColor(46, 28, 26), MakeColor(34, 26, 28),
        MakeColor(22, 20, 26), MakeColor(12, 13, 20),  MakeColor(5, 6, 11),
    };
    for (int band = 0; band < 5; ++band) {
        for (int i = 0; i < kSegments; ++i) {
            const float angle0 = DX_PI_F * 2.0f * i / kSegments;
            const float angle1 = DX_PI_F * 2.0f * (i + 1) / kSegments;
            // 方角で地平線の色味を変え、非常灯側と端末光側の街明かりを作る。
            const auto horizonTint = [&](float angle, const COLOR_U8& base) {
                if (band > 1) {
                    return base;
                }
                const float rate = 0.5f + 0.5f * std::cos(angle - 0.7f);
                const COLOR_U8 tint = MixColor(ScaleColor(palette.magenta, 0.30f),
                                               ScaleColor(palette.cyan, 0.26f),
                                               rate);
                return MixColor(base, tint, band == 0 ? 0.55f : 0.30f);
            };
            const auto point = [&](float angle, float y) {
                return VGet(std::cos(angle) * kSkyRadius, y,
                            std::sin(angle) * kSkyRadius);
            };
            const VECTOR normal = VGet(-std::cos(angle0), 0.0f, -std::sin(angle0));
            AddQuadGradient(opaque, point(angle0, kBandHeights[band]),
                            horizonTint(angle0, bandColors[band]),
                            point(angle1, kBandHeights[band]),
                            horizonTint(angle1, bandColors[band]),
                            point(angle1, kBandHeights[band + 1]),
                            horizonTint(angle1, bandColors[band + 1]),
                            point(angle0, kBandHeights[band + 1]),
                            horizonTint(angle0, bandColors[band + 1]), normal);
        }
    }

    // 地平線の滲み。ビル群の後ろで街明かりが空へ溶ける部分。
    for (int i = 0; i < kSegments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / kSegments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / kSegments;
        const auto glowColor = [&](float angle) {
            const float rate = 0.5f + 0.5f * std::cos(angle - 0.7f);
            return ScaleColor(MixColor(palette.magenta, palette.cyan, rate),
                              0.12f);
        };
        const auto point = [&](float angle, float y) {
            return VGet(std::cos(angle) * 228.0f, y, std::sin(angle) * 228.0f);
        };
        const COLOR_U8 black = MakeColor(0, 0, 0);
        AddQuadGradient(glow, point(angle0, 0.0f), glowColor(angle0),
                        point(angle1, 0.0f), glowColor(angle1),
                        point(angle1, 26.0f), black, point(angle0, 26.0f),
                        black, VGet(-std::cos(angle0), 0.0f, -std::sin(angle0)));
    }

    // 星。決定的配置で、明るいものだけ瞬かせる。
    constexpr int kStarCount = 240;
    for (int i = 0; i < kStarCount; ++i) {
        const std::uint32_t seed = 1000u + static_cast<std::uint32_t>(i) * 37u;
        const float azimuth = Hash01(seed) * DX_PI_F * 2.0f;
        const float elevation = HashRange(seed + 1u, 0.16f, 1.35f);
        const VECTOR direction = VGet(std::cos(azimuth) * std::cos(elevation),
                                      std::sin(elevation),
                                      std::sin(azimuth) * std::cos(elevation));
        const VECTOR center = VScale(direction, 224.0f);
        VECTOR right = VCross(VGet(0.0f, 1.0f, 0.0f), direction);
        const float rightLength = VSize(right);
        if (rightLength < 0.001f) {
            continue;
        }
        right = VScale(right, 1.0f / rightLength);
        const VECTOR up = VCross(direction, right);
        float brightness = HashRange(seed + 2u, 0.25f, 0.95f);
        if (Hash01(seed + 3u) > 0.72f) {
            brightness *= 0.65f + 0.35f * std::sin(
                elapsedSeconds * HashRange(seed + 4u, 1.2f, 3.4f) +
                Hash01(seed + 5u) * DX_PI_F * 2.0f);
        }
        const COLOR_U8 starColor = ScaleColor(
            Hash01(seed + 6u) > 0.82f ? MakeColor(255, 226, 190)
                                       : MakeColor(225, 215, 200),
            brightness);
        const float size = HashRange(seed + 7u, 0.45f, 1.25f);
        AddFaceQuad(glow, center, right, up, size, size, starColor);
    }

    // 月。円盤とクレーター、加算の暈で作る。
    VECTOR moonDirection = VGet(-0.48f, 0.58f, 0.66f);
    moonDirection = VScale(moonDirection, 1.0f / VSize(moonDirection));
    const VECTOR moonCenter = VScale(moonDirection, 216.0f);
    VECTOR moonRight = VCross(VGet(0.0f, 1.0f, 0.0f), moonDirection);
    moonRight = VScale(moonRight, 1.0f / VSize(moonRight));
    const VECTOR moonUp = VCross(moonDirection, moonRight);
    constexpr float kMoonRadius = 10.0f;
    constexpr int kMoonSegments = 36;
    for (int i = 0; i < kMoonSegments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / kMoonSegments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / kMoonSegments;
        const auto rim = [&](float angle, float radius) {
            return VAdd(moonCenter,
                        VAdd(VScale(moonRight, std::cos(angle) * radius),
                             VScale(moonUp, std::sin(angle) * radius)));
        };
        AddTriangleGradient(opaque, moonCenter, MakeColor(238, 214, 190),
                            rim(angle0, kMoonRadius), MakeColor(176, 142, 128),
                            rim(angle1, kMoonRadius), MakeColor(176, 142, 128),
                            VScale(moonDirection, -1.0f));
        // 暈は内側から外側へ黒へ落とす加算の輪。
        AddQuadGradient(glow, rim(angle0, kMoonRadius),
                        MakeColor(96, 52, 40), rim(angle1, kMoonRadius),
                        MakeColor(96, 52, 40), rim(angle1, kMoonRadius * 2.6f),
                        MakeColor(0, 0, 0), rim(angle0, kMoonRadius * 2.6f),
                        MakeColor(0, 0, 0), VScale(moonDirection, -1.0f));
    }
    // クレーターは月面よりわずかに手前の暗い小円盤。
    constexpr float kCraters[5][3] = {
        {-3.2f, 2.4f, 1.9f}, {2.8f, 3.6f, 1.3f}, {1.2f, -2.8f, 2.2f},
        {-4.4f, -2.2f, 1.1f}, {4.6f, -0.6f, 0.9f},
    };
    for (const auto& crater : kCraters) {
        const VECTOR craterCenter = VAdd(
            moonCenter,
            VAdd(VScale(moonRight, crater[0]),
                 VAdd(VScale(moonUp, crater[1]),
                      VScale(moonDirection, -0.4f))));
        for (int i = 0; i < 14; ++i) {
            const float angle0 = DX_PI_F * 2.0f * i / 14;
            const float angle1 = DX_PI_F * 2.0f * (i + 1) / 14;
            const auto rim = [&](float angle) {
                return VAdd(craterCenter,
                            VAdd(VScale(moonRight, std::cos(angle) * crater[2]),
                                 VScale(moonUp, std::sin(angle) * crater[2])));
            };
            AddTriangle(opaque, craterCenter, rim(angle0), rim(angle1),
                        VScale(moonDirection, -1.0f), MakeColor(150, 118, 106));
        }
    }
}

/// @brief 床を組み立てる。パネル・継ぎ目・中央サークル・ネオンの反射。
void BuildFloor(float elapsedSeconds, const Palette& palette,
                std::vector<VERTEX3D>& opaque, std::vector<VERTEX3D>& glow)
{
    const float halfSize = Arena::kHalfSize;
    // 継ぎ目の下地。パネルの隙間から覗く暗い溝になる。
    AddFlatQuad(opaque, 0.0f, 0.0f, halfSize, halfSize, -0.04f,
                MakeColor(16, 13, 11));

    constexpr int kPanelCount = 16;
    constexpr float kPanelSize = 4.25f;
    for (int panelZ = 0; panelZ < kPanelCount; ++panelZ) {
        for (int panelX = 0; panelX < kPanelCount; ++panelX) {
            const float centerX = -halfSize + (panelX + 0.5f) * kPanelSize;
            const float centerZ = -halfSize + (panelZ + 0.5f) * kPanelSize;
            const std::uint32_t seed =
                5000u + static_cast<std::uint32_t>(panelZ * kPanelCount + panelX) * 13u;
            COLOR_U8 base = ((panelX + panelZ) % 2 == 0) ? palette.floorDark
                                                          : palette.floorLight;
            // 市松の単調さを消すため、明暗差は弱めにして個体差と中心の明るさを足す。
            const float distanceRate =
                std::sqrt(centerX * centerX + centerZ * centerZ) / (halfSize * 1.42f);
            float shade = HashRange(seed, 0.88f, 1.10f) * (1.10f - 0.24f * distanceRate);
            // 大きな区画ごとに色温度を少し変え、床の区切りを感じさせる。
            if ((panelX / 4 + panelZ / 4) % 2 == 0) {
                base = MixColor(base, MakeColor(58, 50, 44), 0.35f);
            } else {
                base = MixColor(base, MakeColor(52, 40, 34), 0.30f);
            }
            const COLOR_U8 color = ScaleColor(base, shade);
            // 継ぎ目は主要格子で太くする。距離感の目盛りになる。
            const float insetX = (panelX % 4 == 0) ? 0.10f : 0.045f;
            const float insetZ = (panelZ % 4 == 0) ? 0.10f : 0.045f;
            const float halfPanel = kPanelSize * 0.5f;
            // 光源側の角をわずかに明るくし、磨いた床の照り返しを疑似表現する。
            AddQuadGradient(
                opaque, VGet(centerX - halfPanel + insetX, 0.0f,
                             centerZ - halfPanel + insetZ),
                ScaleColor(color, 0.94f),
                VGet(centerX + halfPanel - insetX, 0.0f,
                     centerZ - halfPanel + insetZ),
                ScaleColor(color, 1.0f),
                VGet(centerX + halfPanel - insetX, 0.0f,
                     centerZ + halfPanel - insetZ),
                ScaleColor(color, 1.08f),
                VGet(centerX - halfPanel + insetX, 0.0f,
                     centerZ + halfPanel - insetZ),
                ScaleColor(color, 1.0f), VGet(0.0f, 1.0f, 0.0f));
        }
    }

    // 汚れと擦れ跡。格子に沿わない跡が床の使用感と速度感を作る。
    for (int i = 0; i < 52; ++i) {
        const std::uint32_t seed = 8000u + static_cast<std::uint32_t>(i) * 29u;
        const float x = HashRange(seed, -halfSize + 2.0f, halfSize - 2.0f);
        const float z = HashRange(seed + 1u, -halfSize + 2.0f, halfSize - 2.0f);
        AddRotatedFlatQuad(opaque, x, z, HashRange(seed + 2u, 0.6f, 2.0f),
                           HashRange(seed + 3u, 0.2f, 0.65f),
                           Hash01(seed + 4u) * DX_PI_F, 0.006f,
                           ScaleColor(MakeColor(30, 24, 20),
                                      HashRange(seed + 5u, 0.9f, 1.08f)));
    }
    for (int i = 0; i < 34; ++i) {
        const std::uint32_t seed = 9500u + static_cast<std::uint32_t>(i) * 31u;
        const float x = HashRange(seed, -halfSize + 2.0f, halfSize - 2.0f);
        const float z = HashRange(seed + 1u, -halfSize + 2.0f, halfSize - 2.0f);
        const float yaw = Hash01(seed + 2u) * DX_PI_F;
        const float length = HashRange(seed + 3u, 1.2f, 3.4f);
        const VECTOR from = VGet(x, 0.012f, z);
        const VECTOR to = VGet(x + std::cos(yaw) * length, 0.012f,
                               z + std::sin(yaw) * length);
        const COLOR_U8 scuff = ScaleColor(MakeColor(215, 175, 145),
                                          HashRange(seed + 4u, 0.04f, 0.10f));
        AddFlatSegment(glow, from, to, 0.035f, scuff, MakeColor(0, 0, 0));
    }

    // 主要格子の発光ライン。中央の十字だけマゼンタで強くする。
    for (float offset = -25.5f; offset <= 25.5f; offset += 8.5f) {
        if (std::abs(offset) < 0.01f) {
            continue;
        }
        const COLOR_U8 line = ScaleColor(palette.cyan, 0.15f);
        AddFlatSegment(glow, VGet(offset, 0.018f, -halfSize),
                       VGet(offset, 0.018f, halfSize), 0.035f, line, line);
        AddFlatSegment(glow, VGet(-halfSize, 0.018f, offset),
                       VGet(halfSize, 0.018f, offset), 0.035f, line, line);
    }
    const float centerPulse = 0.82f + 0.18f * std::sin(elapsedSeconds * 2.0f);
    const COLOR_U8 crossLine = ScaleColor(palette.magenta, 0.34f * centerPulse);
    AddFlatSegment(glow, VGet(0.0f, 0.02f, -halfSize), VGet(0.0f, 0.02f, halfSize),
                   0.055f, crossLine, crossLine);
    AddFlatSegment(glow, VGet(-halfSize, 0.02f, 0.0f), VGet(halfSize, 0.02f, 0.0f),
                   0.055f, crossLine, crossLine);
    // 十字上の金の目盛り。移動距離の読み取りを助ける。
    for (float offset = -29.75f; offset <= 29.75f; offset += 4.25f) {
        if (std::abs(offset) < 0.01f) {
            continue;
        }
        const COLOR_U8 tick = ScaleColor(palette.gold, 0.42f);
        AddFlatQuad(glow, offset, 0.0f, 0.05f, 0.34f, 0.022f, tick);
        AddFlatQuad(glow, 0.0f, offset, 0.34f, 0.05f, 0.022f, tick);
    }

    // 中央サークル。光の溜まり、二重の輪、目盛りで戦闘の中心を示す。
    AddFlatDisc(glow, 0.0f, 0.014f, 0.0f, 7.4f,
                ScaleColor(palette.magenta, 0.15f * centerPulse),
                MakeColor(0, 0, 0), 48);
    AddFlatRing(glow, 0.0f, 0.026f, 0.0f, 5.72f, 6.0f,
                ScaleColor(palette.magenta, 0.92f * centerPulse),
                ScaleColor(palette.magenta, 0.55f * centerPulse), 64);
    AddFlatRing(glow, 0.0f, 0.024f, 0.0f, 6.28f, 6.42f,
                ScaleColor(palette.gold, 0.55f), ScaleColor(palette.gold, 0.30f),
                64);
    AddFlatRing(glow, 0.0f, 0.022f, 0.0f, 11.86f, 12.02f,
                ScaleColor(palette.cyan, 0.52f), ScaleColor(palette.cyan, 0.30f),
                72);
    AddFlatRing(glow, 0.0f, 0.02f, 0.0f, 19.9f, 20.06f,
                ScaleColor(palette.cyan, 0.26f), ScaleColor(palette.cyan, 0.14f),
                96, 4);
    for (int i = 0; i < 24; ++i) {
        const float angle = DX_PI_F * 2.0f * i / 24;
        const bool isMajor = (i % 6 == 0);
        const COLOR_U8 tick = ScaleColor(isMajor ? palette.gold : palette.cyan,
                                         isMajor ? 0.85f : 0.45f);
        const float inner = 6.65f;
        const float outer = isMajor ? 7.45f : 7.05f;
        AddFlatSegment(glow, VGet(std::cos(angle) * inner, 0.026f,
                                  std::sin(angle) * inner),
                       VGet(std::cos(angle) * outer, 0.026f,
                            std::sin(angle) * outer),
                       isMajor ? 0.07f : 0.045f, tick, tick);
    }
    // 中央の菱形紋。回転させず、方位の基準として固定する。
    for (int i = 0; i < 4; ++i) {
        const float angle0 = DX_PI_F * 0.5f * i;
        const float angle1 = DX_PI_F * 0.5f * (i + 1);
        const COLOR_U8 edge = ScaleColor(palette.gold, 0.75f);
        AddFlatSegment(glow, VGet(std::cos(angle0) * 1.7f, 0.028f,
                                  std::sin(angle0) * 1.7f),
                       VGet(std::cos(angle1) * 1.7f, 0.028f,
                            std::sin(angle1) * 1.7f),
                       0.045f, edge, edge);
    }
    AddFlatDisc(glow, 0.0f, 0.02f, 0.0f, 0.55f, ScaleColor(palette.gold, 0.5f),
                MakeColor(0, 0, 0), 24);

    // 境界のネオンが床へ映る反射 streak。壁から内側へ減衰させる。
    struct WallGlow {
        float normalX;
        float normalZ;
        COLOR_U8 color;
    };
    const WallGlow wallGlows[4] = {
        {0.0f, -1.0f, palette.cyan},   // +Z側の壁から内向き
        {0.0f, 1.0f, palette.magenta}, // -Z側
        {-1.0f, 0.0f, palette.cyan},   // +X側
        {1.0f, 0.0f, palette.magenta}, // -X側
    };
    for (int side = 0; side < 4; ++side) {
        const WallGlow& wallGlow = wallGlows[side];
        for (int i = 0; i < 18; ++i) {
            const std::uint32_t seed =
                12000u + static_cast<std::uint32_t>(side * 100 + i) * 17u;
            const float along = HashRange(seed, -halfSize + 1.5f, halfSize - 1.5f);
            const float length = HashRange(seed + 1u, 3.5f, 10.5f);
            const float startX = (wallGlow.normalX == 0.0f)
                                     ? along
                                     : -wallGlow.normalX * (halfSize - 0.15f);
            const float startZ = (wallGlow.normalZ == 0.0f)
                                     ? along
                                     : -wallGlow.normalZ * (halfSize - 0.15f);
            float flicker = HashRange(seed + 2u, 0.22f, 0.44f);
            if (Hash01(seed + 3u) > 0.8f) {
                flicker *= 0.7f + 0.3f * std::sin(elapsedSeconds * 5.0f +
                                                   Hash01(seed + 4u) * 6.28f);
            }
            AddFlatSegment(
                glow, VGet(startX, 0.016f, startZ),
                VGet(startX + wallGlow.normalX * length, 0.016f,
                     startZ + wallGlow.normalZ * length),
                HashRange(seed + 5u, 0.11f, 0.28f),
                ScaleColor(wallGlow.color, flicker), MakeColor(0, 0, 0));
        }
        // 境界際の発光ライン。エリアの端を床でも示す。
        const COLOR_U8 edgeLine = ScaleColor(wallGlow.color, 0.85f);
        const float inset = halfSize - 0.32f;
        if (wallGlow.normalX == 0.0f) {
            const float z = -wallGlow.normalZ * inset;
            AddFlatSegment(glow, VGet(-halfSize, 0.024f, z),
                           VGet(halfSize, 0.024f, z), 0.08f, edgeLine, edgeLine);
        } else {
            const float x = -wallGlow.normalX * inset;
            AddFlatSegment(glow, VGet(x, 0.024f, -halfSize),
                           VGet(x, 0.024f, halfSize), 0.08f, edgeLine, edgeLine);
        }
    }
    // 四隅の金のパッド。境界ラインの交点を締める。
    for (int corner = 0; corner < 4; ++corner) {
        const float x = (corner % 2 == 0 ? -1.0f : 1.0f) * (halfSize - 0.32f);
        const float z = (corner < 2 ? -1.0f : 1.0f) * (halfSize - 0.32f);
        AddFlatQuad(glow, x, z, 0.34f, 0.34f, 0.028f,
                    ScaleColor(palette.gold, 0.8f));
    }
}

/// @brief 境界壁の1辺。沿う方向と内向きで造形を共通化する。
struct WallSide {
    VECTOR origin;  // 内側面の中心（床面）
    VECTOR tangent; // 壁に沿う方向
    VECTOR inward;  // アリーナ中心へ向かう方向
    COLOR_U8 accent;
};

VECTOR WallPoint(const WallSide& side, float along, float inwardOffset, float y)
{
    return VAdd(side.origin,
                VAdd(VScale(side.tangent, along),
                     VAdd(VScale(side.inward, inwardOffset), VGet(0.0f, y, 0.0f))));
}

/// @brief 壁に沿った軸平行の箱。along と inwardOffset の範囲で指定する。
void AddWallBox(std::vector<VERTEX3D>& geometry, const WallSide& side,
                float alongMinimum, float alongMaximum,
                float offsetMinimum, float offsetMaximum,
                float yMinimum, float yMaximum, const COLOR_U8& color)
{
    const VECTOR corner0 = WallPoint(side, alongMinimum, offsetMinimum, yMinimum);
    const VECTOR corner1 = WallPoint(side, alongMaximum, offsetMaximum, yMaximum);
    AddBox(geometry,
           VGet(std::min(corner0.x, corner1.x), yMinimum,
                std::min(corner0.z, corner1.z)),
           VGet(std::max(corner0.x, corner1.x), yMaximum,
                std::max(corner0.z, corner1.z)),
           color);
}

/// @brief 境界壁と四隅の塔を組み立てる。衝突面は内側面のまま変えない。
void BuildBoundary(float elapsedSeconds, const Palette& palette,
                   std::vector<VERTEX3D>& opaque, std::vector<VERTEX3D>& glow)
{
    const float halfSize = Arena::kHalfSize;
    const float wallOuter = halfSize + kWallThickness;
    // 壁本体。衝突・レイキャストの形状と一致させるため寸法は従来どおり。
    AddBox(opaque, VGet(-wallOuter, 0.0f, halfSize),
           VGet(wallOuter, kWallHeight, wallOuter), palette.wall);
    AddBox(opaque, VGet(-wallOuter, 0.0f, -wallOuter),
           VGet(wallOuter, kWallHeight, -halfSize), palette.wall);
    AddBox(opaque, VGet(halfSize, 0.0f, -halfSize),
           VGet(wallOuter, kWallHeight, halfSize), palette.wall);
    AddBox(opaque, VGet(-wallOuter, 0.0f, -halfSize),
           VGet(-halfSize, kWallHeight, halfSize), palette.wall);

    const WallSide sides[4] = {
        {VGet(0.0f, 0.0f, halfSize), VGet(1.0f, 0.0f, 0.0f),
         VGet(0.0f, 0.0f, -1.0f), palette.cyan},
        {VGet(0.0f, 0.0f, -halfSize), VGet(-1.0f, 0.0f, 0.0f),
         VGet(0.0f, 0.0f, 1.0f), palette.magenta},
        {VGet(halfSize, 0.0f, 0.0f), VGet(0.0f, 0.0f, -1.0f),
         VGet(-1.0f, 0.0f, 0.0f), palette.cyan},
        {VGet(-halfSize, 0.0f, 0.0f), VGet(0.0f, 0.0f, 1.0f),
         VGet(1.0f, 0.0f, 0.0f), palette.magenta},
    };

    for (int sideIndex = 0; sideIndex < 4; ++sideIndex) {
        const WallSide& side = sides[sideIndex];
        const float pulse =
            0.85f + 0.15f * std::sin(elapsedSeconds * 2.2f + sideIndex * 1.57f);

        // 天板。壁の厚みより少し張り出させ、縁のラインで輪郭を締める。
        AddWallBox(opaque, side, -wallOuter, wallOuter, -1.18f, 0.16f,
                   kWallHeight, kWallHeight + 0.3f, palette.concreteDark);
        AddWallBox(glow, side, -halfSize, halfSize, 0.10f, 0.18f,
                   kWallHeight + 0.08f, kWallHeight + 0.2f,
                   ScaleColor(side.accent, 0.9f * pulse));
        // 上部のネオン帯と、その上へ滲む光。
        AddWallBox(glow, side, -halfSize, halfSize, 0.0f, 0.07f,
                   kWallHeight - 0.42f, kWallHeight - 0.16f,
                   ScaleColor(side.accent, pulse));
        AddFaceQuadGradient(
            glow, WallPoint(side, 0.0f, 0.05f, kWallHeight + 0.85f),
            side.tangent, VGet(0.0f, 1.0f, 0.0f), halfSize, 0.85f,
            ScaleColor(side.accent, 0.20f * pulse), MakeColor(0, 0, 0));
        // 中段の金の帯。壁面の単調さを切り、視線の高さの目安にする。
        AddWallBox(opaque, side, -halfSize, halfSize, 0.0f, 0.05f, 3.02f, 3.16f,
                   ScaleColor(palette.gold, 0.55f));
        // 足元のスカートと危険表示。衝突面からの張り出しは小さく抑える。
        AddWallBox(opaque, side, -halfSize, halfSize, 0.0f, 0.14f, 0.0f, 0.78f,
                   palette.metalDark);
        AddHazardStripes(opaque, WallPoint(side, -halfSize, 0.15f, 0.0f),
                         side.tangent, halfSize * 2.0f, 0.16f, 0.34f,
                         ScaleColor(palette.gold, 0.62f),
                         ScaleColor(palette.metalDark, 0.8f));

        // 壁面パネルと斜めの補強材。区画ごとに明るさを変える。
        for (int panel = 0; panel < 8; ++panel) {
            const float centerAlong = -halfSize + (panel + 0.5f) * 8.5f;
            const std::uint32_t seed =
                20000u + static_cast<std::uint32_t>(sideIndex * 40 + panel) * 7u;
            const COLOR_U8 panelColor =
                ScaleColor(palette.wallPanel, HashRange(seed, 0.85f, 1.12f));
            AddFaceQuad(opaque, WallPoint(side, centerAlong, 0.03f, 3.0f),
                        side.tangent, VGet(0.0f, 1.0f, 0.0f), 3.55f, 1.72f,
                        panelColor);
            // パネル上端の細い発光と、斜め材の影。
            AddFaceQuad(glow, WallPoint(side, centerAlong, 0.05f, 4.78f),
                        side.tangent, VGet(0.0f, 1.0f, 0.0f), 3.55f, 0.035f,
                        ScaleColor(side.accent, 0.38f * pulse));
            const VECTOR braceFrom =
                WallPoint(side, centerAlong - 3.3f, 0.05f, 1.45f);
            const VECTOR braceTo = WallPoint(side, centerAlong + 3.3f, 0.05f, 2.85f);
            VECTOR braceWidth = VCross(VSub(braceTo, braceFrom), side.inward);
            braceWidth = VScale(braceWidth, 1.0f / VSize(braceWidth));
            AddSegmentQuad(opaque, braceFrom, braceTo, braceWidth, 0.09f,
                           ScaleColor(palette.metalDark, 1.25f),
                           ScaleColor(palette.metalDark, 1.25f));
        }

        // 付け柱。縦の発光ラインを通し、壁の区切りと距離感を作る。
        for (int pilaster = 0; pilaster < 7; ++pilaster) {
            const float along = -25.5f + pilaster * 8.5f;
            AddWallBox(opaque, side, along - 0.55f, along + 0.55f, 0.0f, 0.34f,
                       0.0f, kWallHeight + 0.3f, palette.concreteDark);
            AddFaceQuad(opaque, WallPoint(side, along, 0.35f, 3.05f),
                        side.tangent, VGet(0.0f, 1.0f, 0.0f), 0.34f, 2.15f,
                        palette.wallPanel);
            AddWallBox(glow, side, along - 0.07f, along + 0.07f, 0.34f, 0.41f,
                       0.95f, 5.15f, ScaleColor(side.accent, 0.95f * pulse));
            // 付け柱の頭の金の標識灯。明滅の位相をずらして流れを作る。
            const float lampPulse =
                0.55f + 0.45f * std::sin(elapsedSeconds * 3.0f + pilaster * 0.9f +
                                         sideIndex * 1.7f);
            AddFaceQuad(glow, WallPoint(side, along, 0.42f, 5.55f), side.tangent,
                        VGet(0.0f, 1.0f, 0.0f), 0.16f, 0.16f,
                        ScaleColor(palette.gold, lampPulse));
        }
    }

    // 四隅の塔。境界の角を示し、金の光柱で遠くからも方位が分かるようにする。
    for (int corner = 0; corner < 4; ++corner) {
        const float signX = (corner % 2 == 0) ? -1.0f : 1.0f;
        const float signZ = (corner < 2) ? -1.0f : 1.0f;
        const float centerX = signX * (halfSize + 1.0f);
        const float centerZ = signZ * (halfSize + 1.0f);
        AddChamferedPrism(opaque, centerX, centerZ, 1.45f, 1.45f, 0.0f, 8.6f,
                          0.5f, palette.concreteDark);
        AddChamferedPrism(opaque, centerX, centerZ, 1.62f, 1.62f, 8.6f, 9.05f,
                          0.55f, palette.metalDark);
        AddChamferedPrism(opaque, centerX, centerZ, 0.95f, 0.95f, 9.05f, 9.7f,
                          0.35f, palette.concreteDark);
        // 内側を向く斜め面の縦ライン。
        const VECTOR diagonal = VGet(-signX * 0.7071f, 0.0f, -signZ * 0.7071f);
        const VECTOR faceCenter =
            VGet(centerX + diagonal.x * 1.28f, 4.4f, centerZ + diagonal.z * 1.28f);
        const VECTOR faceRight = VGet(-diagonal.z, 0.0f, diagonal.x);
        AddFaceQuad(glow, faceCenter, faceRight, VGet(0.0f, 1.0f, 0.0f), 0.09f,
                    3.6f, ScaleColor(palette.gold, 0.95f));
        const float beaconPulse =
            0.6f + 0.4f * std::sin(elapsedSeconds * 2.6f + corner * 1.57f);
        AddLightBeam(glow, centerX, centerZ, 9.7f, 30.0f, 0.55f, 0.16f,
                     ScaleColor(palette.gold, 0.42f * beaconPulse));
        AddFlatDisc(glow, centerX, 9.78f, centerZ, 1.15f,
                    ScaleColor(palette.gold, 0.55f * beaconPulse),
                    MakeColor(0, 0, 0), 20);
    }
}

/// @brief 柱と遮蔽物を組み立てる。装飾の張り出しは衝突形状から大きく外さない。
void BuildObstacles(float elapsedSeconds, const Palette& palette,
                    std::vector<VERTEX3D>& opaque, std::vector<VERTEX3D>& glow)
{
    const std::vector<Obstacle>& obstacles = Obstacles();
    for (std::size_t i = 0; i < obstacles.size(); ++i) {
        const Obstacle& obstacle = obstacles[i];
        const COLOR_U8 accent = (i % 2 == 0) ? palette.cyan : palette.magenta;
        const float pulse =
            0.86f + 0.14f * std::sin(elapsedSeconds * 2.4f + i * 0.8f);
        const COLOR_U8 bodyColor = ScaleColor(
            obstacle.isPillar ? palette.concrete : palette.concreteDark,
            HashRange(30000u + static_cast<std::uint32_t>(i) * 11u, 0.92f, 1.08f));

        if (obstacle.isPillar) {
            // 二段の台座。張り出しは小さくし、足元の接地感だけを足す。
            AddChamferedPrism(opaque, obstacle.centerX, obstacle.centerZ,
                              obstacle.halfWidth + 0.24f,
                              obstacle.halfDepth + 0.24f, 0.0f, 0.32f, 0.34f,
                              palette.metalDark);
            AddChamferedPrism(opaque, obstacle.centerX, obstacle.centerZ,
                              obstacle.halfWidth + 0.12f,
                              obstacle.halfDepth + 0.12f, 0.32f, 0.6f, 0.3f,
                              palette.concreteDark);
            // 本体は面取りした柱。衝突の箱より角だけが内側へ入る。
            AddChamferedPrism(opaque, obstacle.centerX, obstacle.centerZ,
                              obstacle.halfWidth, obstacle.halfDepth, 0.6f,
                              obstacle.height - 0.55f, 0.4f, bodyColor);
            // 中段の帯と発光ラインで高さの区切りを作る。
            for (int band = 0; band < 2; ++band) {
                const float bandY = obstacle.height * (band == 0 ? 0.38f : 0.68f);
                AddChamferedPrism(opaque, obstacle.centerX, obstacle.centerZ,
                                  obstacle.halfWidth + 0.05f,
                                  obstacle.halfDepth + 0.05f, bandY, bandY + 0.24f,
                                  0.42f, palette.metalDark);
                AddChamferedPrism(glow, obstacle.centerX, obstacle.centerZ,
                                  obstacle.halfWidth + 0.07f,
                                  obstacle.halfDepth + 0.07f, bandY + 0.26f,
                                  bandY + 0.34f, 0.44f,
                                  ScaleColor(accent, 0.55f * pulse));
            }
            // 天板と上部ブロック。上面の発光枠で柱の頭を示す。
            AddChamferedPrism(opaque, obstacle.centerX, obstacle.centerZ,
                              obstacle.halfWidth + 0.16f,
                              obstacle.halfDepth + 0.16f, obstacle.height - 0.55f,
                              obstacle.height - 0.2f, 0.42f, palette.concreteDark);
            AddChamferedPrism(opaque, obstacle.centerX, obstacle.centerZ,
                              obstacle.halfWidth - 0.38f,
                              obstacle.halfDepth - 0.38f, obstacle.height - 0.2f,
                              obstacle.height, 0.3f, bodyColor);
            const float frameHalf = obstacle.halfWidth - 0.18f;
            const COLOR_U8 frameColor = ScaleColor(accent, 0.85f * pulse);
            const float frameY = obstacle.height + 0.02f;
            AddFlatSegment(glow, VGet(obstacle.centerX - frameHalf, frameY,
                                      obstacle.centerZ - frameHalf),
                           VGet(obstacle.centerX + frameHalf, frameY,
                                obstacle.centerZ - frameHalf),
                           0.05f, frameColor, frameColor);
            AddFlatSegment(glow, VGet(obstacle.centerX - frameHalf, frameY,
                                      obstacle.centerZ + frameHalf),
                           VGet(obstacle.centerX + frameHalf, frameY,
                                obstacle.centerZ + frameHalf),
                           0.05f, frameColor, frameColor);
            AddFlatSegment(glow, VGet(obstacle.centerX - frameHalf, frameY,
                                      obstacle.centerZ - frameHalf),
                           VGet(obstacle.centerX - frameHalf, frameY,
                                obstacle.centerZ + frameHalf),
                           0.05f, frameColor, frameColor);
            AddFlatSegment(glow, VGet(obstacle.centerX + frameHalf, frameY,
                                      obstacle.centerZ - frameHalf),
                           VGet(obstacle.centerX + frameHalf, frameY,
                                obstacle.centerZ + frameHalf),
                           0.05f, frameColor, frameColor);

            // 四面の埋め込みパネルと中央の縦ライン。
            const VECTOR faceNormals[4] = {
                VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 0.0f, -1.0f),
                VGet(1.0f, 0.0f, 0.0f), VGet(-1.0f, 0.0f, 0.0f),
            };
            for (const VECTOR& normal : faceNormals) {
                const float faceDistance =
                    (normal.x != 0.0f) ? obstacle.halfWidth : obstacle.halfDepth;
                const VECTOR right = VGet(-normal.z, 0.0f, normal.x);
                const VECTOR center = VAdd(
                    VGet(obstacle.centerX, obstacle.height * 0.52f, obstacle.centerZ),
                    VScale(normal, faceDistance + 0.02f));
                AddFaceQuad(opaque, center, right, VGet(0.0f, 1.0f, 0.0f),
                            obstacle.halfWidth * 0.52f, obstacle.height * 0.34f,
                            ScaleColor(bodyColor, 0.72f));
                AddFaceQuad(glow, VAdd(center, VScale(normal, 0.02f)), right,
                            VGet(0.0f, 1.0f, 0.0f), 0.08f,
                            obstacle.height * 0.40f,
                            ScaleColor(accent, 0.95f * pulse));
                // 台座の危険表示。
                const VECTOR stripeStart = VAdd(
                    VGet(obstacle.centerX, 0.0f, obstacle.centerZ),
                    VAdd(VScale(normal, faceDistance + 0.26f),
                         VScale(right, -obstacle.halfWidth)));
                AddHazardStripes(opaque, stripeStart, right,
                                 obstacle.halfWidth * 2.0f, 0.05f, 0.22f,
                                 ScaleColor(palette.gold, 0.58f),
                                 ScaleColor(palette.metalDark, 0.85f));
            }
            // 面取り面の細い発光で、柱の角の輪郭を拾う。
            for (int corner = 0; corner < 4; ++corner) {
                const float signX = (corner % 2 == 0) ? -1.0f : 1.0f;
                const float signZ = (corner < 2) ? -1.0f : 1.0f;
                const VECTOR diagonal =
                    VGet(signX * 0.7071f, 0.0f, signZ * 0.7071f);
                const float faceDistance =
                    (obstacle.halfWidth - 0.2f) * 1.4142f;
                const VECTOR center = VAdd(
                    VGet(obstacle.centerX, obstacle.height * 0.52f, obstacle.centerZ),
                    VScale(diagonal, faceDistance + 0.02f));
                AddFaceQuad(glow, center, VGet(-diagonal.z, 0.0f, diagonal.x),
                            VGet(0.0f, 1.0f, 0.0f), 0.035f,
                            obstacle.height * 0.36f,
                            ScaleColor(accent, 0.42f * pulse));
            }

            // 柱頭からの光柱。四隅は強く、中距離は控えめにして視界を塞がない。
            const bool isCornerPillar = obstacle.height >= 9.5f;
            const float beamPulse =
                0.72f + 0.28f * std::sin(elapsedSeconds * 1.6f + i * 1.3f);
            AddLightBeam(glow, obstacle.centerX, obstacle.centerZ, obstacle.height,
                         obstacle.height + (isCornerPillar ? 20.0f : 13.0f),
                         isCornerPillar ? 0.85f : 0.55f, 0.2f,
                         ScaleColor(accent,
                                    (isCornerPillar ? 0.40f : 0.24f) * beamPulse));
            // 足元の光の溜まりと、外向きの反射 streak。
            AddFlatDisc(glow, obstacle.centerX, 0.018f, obstacle.centerZ,
                        obstacle.halfWidth + 1.9f,
                        ScaleColor(accent, 0.16f * pulse), MakeColor(0, 0, 0), 28);
            VECTOR outward = VGet(obstacle.centerX, 0.0f, obstacle.centerZ);
            outward = VScale(outward, 1.0f / VSize(outward));
            const VECTOR streakFrom = VAdd(
                VGet(obstacle.centerX, 0.02f, obstacle.centerZ),
                VScale(outward, obstacle.halfWidth + 0.3f));
            const VECTOR streakTo = VAdd(streakFrom, VScale(outward, 4.2f));
            AddFlatSegment(glow, streakFrom, streakTo, 0.22f,
                           ScaleColor(accent, 0.24f * pulse), MakeColor(0, 0, 0));
        } else {
            // 低い遮蔽物。天板・端部・埋め込み面で箱らしさを消す。
            const bool isLongAlongX = obstacle.halfWidth > obstacle.halfDepth;
            AddChamferedPrism(opaque, obstacle.centerX, obstacle.centerZ,
                              obstacle.halfWidth + 0.07f,
                              obstacle.halfDepth + 0.07f, 0.0f, 0.2f, 0.24f,
                              palette.metalDark);
            AddChamferedPrism(opaque, obstacle.centerX, obstacle.centerZ,
                              obstacle.halfWidth, obstacle.halfDepth, 0.2f,
                              obstacle.height - 0.18f, 0.22f, bodyColor);
            AddChamferedPrism(opaque, obstacle.centerX, obstacle.centerZ,
                              obstacle.halfWidth + 0.1f,
                              obstacle.halfDepth + 0.1f, obstacle.height - 0.18f,
                              obstacle.height, 0.26f, palette.concrete);
            // 長辺側の埋め込みパネルと発光帯。
            const VECTOR longNormals[2] = {
                isLongAlongX ? VGet(0.0f, 0.0f, 1.0f) : VGet(1.0f, 0.0f, 0.0f),
                isLongAlongX ? VGet(0.0f, 0.0f, -1.0f) : VGet(-1.0f, 0.0f, 0.0f),
            };
            const float longHalf =
                isLongAlongX ? obstacle.halfWidth : obstacle.halfDepth;
            const float shortHalf =
                isLongAlongX ? obstacle.halfDepth : obstacle.halfWidth;
            for (const VECTOR& normal : longNormals) {
                const VECTOR right = VGet(-normal.z, 0.0f, normal.x);
                const VECTOR center = VAdd(
                    VGet(obstacle.centerX, obstacle.height * 0.52f, obstacle.centerZ),
                    VScale(normal, shortHalf + 0.02f));
                AddFaceQuad(opaque, center, right, VGet(0.0f, 1.0f, 0.0f),
                            longHalf * 0.78f, obstacle.height * 0.26f,
                            ScaleColor(bodyColor, 0.7f));
                AddFaceQuad(glow,
                            VAdd(center, VAdd(VScale(normal, 0.02f),
                                              VGet(0.0f, obstacle.height * 0.3f, 0.0f))),
                            right, VGet(0.0f, 1.0f, 0.0f), longHalf * 0.9f, 0.045f,
                            ScaleColor(accent, 0.9f * pulse));
                // パネルを区切る縦の目地。
                for (int seam = -1; seam <= 1; ++seam) {
                    const VECTOR seamCenter = VAdd(
                        center, VAdd(VScale(right, seam * longHalf * 0.52f),
                                     VScale(normal, 0.015f)));
                    AddFaceQuad(opaque, seamCenter, right, VGet(0.0f, 1.0f, 0.0f),
                                0.035f, obstacle.height * 0.3f,
                                ScaleColor(palette.metalDark, 0.9f));
                }
            }
            // 短辺の端部キャップと危険表示。
            const VECTOR endNormals[2] = {
                isLongAlongX ? VGet(1.0f, 0.0f, 0.0f) : VGet(0.0f, 0.0f, 1.0f),
                isLongAlongX ? VGet(-1.0f, 0.0f, 0.0f) : VGet(0.0f, 0.0f, -1.0f),
            };
            for (const VECTOR& normal : endNormals) {
                const VECTOR right = VGet(-normal.z, 0.0f, normal.x);
                const VECTOR center = VAdd(
                    VGet(obstacle.centerX, obstacle.height * 0.5f, obstacle.centerZ),
                    VScale(normal, longHalf + 0.03f));
                AddFaceQuad(opaque, center, right, VGet(0.0f, 1.0f, 0.0f),
                            shortHalf * 0.72f, obstacle.height * 0.4f,
                            palette.metalDark);
                const VECTOR stripeStart = VAdd(
                    VGet(obstacle.centerX, 0.0f, obstacle.centerZ),
                    VAdd(VScale(normal, longHalf + 0.05f),
                         VScale(right, -shortHalf * 0.8f)));
                AddHazardStripes(opaque, stripeStart, right, shortHalf * 1.6f,
                                 0.24f, 0.2f, ScaleColor(palette.gold, 0.6f),
                                 ScaleColor(palette.metalDark, 0.85f));
            }
            // 天板の長辺ラインと四隅の金の標識。
            const COLOR_U8 topLine = ScaleColor(accent, 0.8f * pulse);
            const float topY = obstacle.height + 0.02f;
            if (isLongAlongX) {
                AddFlatSegment(glow, VGet(obstacle.centerX - longHalf, topY,
                                          obstacle.centerZ - shortHalf),
                               VGet(obstacle.centerX + longHalf, topY,
                                    obstacle.centerZ - shortHalf),
                               0.04f, topLine, topLine);
                AddFlatSegment(glow, VGet(obstacle.centerX - longHalf, topY,
                                          obstacle.centerZ + shortHalf),
                               VGet(obstacle.centerX + longHalf, topY,
                                    obstacle.centerZ + shortHalf),
                               0.04f, topLine, topLine);
            } else {
                AddFlatSegment(glow, VGet(obstacle.centerX - shortHalf, topY,
                                          obstacle.centerZ - longHalf),
                               VGet(obstacle.centerX - shortHalf, topY,
                                    obstacle.centerZ + longHalf),
                               0.04f, topLine, topLine);
                AddFlatSegment(glow, VGet(obstacle.centerX + shortHalf, topY,
                                          obstacle.centerZ - longHalf),
                               VGet(obstacle.centerX + shortHalf, topY,
                                    obstacle.centerZ + longHalf),
                               0.04f, topLine, topLine);
            }
            for (int corner = 0; corner < 4; ++corner) {
                const float signX = (corner % 2 == 0) ? -1.0f : 1.0f;
                const float signZ = (corner < 2) ? -1.0f : 1.0f;
                AddFlatQuad(glow, obstacle.centerX + signX * obstacle.halfWidth,
                            obstacle.centerZ + signZ * obstacle.halfDepth, 0.11f,
                            0.11f, topY, ScaleColor(palette.gold, 0.75f));
            }
            AddFlatDisc(glow, obstacle.centerX, 0.016f, obstacle.centerZ,
                        longHalf + 1.2f, ScaleColor(accent, 0.07f * pulse),
                        MakeColor(0, 0, 0), 24);
        }
    }
}

/// @brief 遠景のビル1棟分。
struct Tower {
    float x;
    float z;
    float width;
    float depth;
    float height;
};

/// @brief 看板風の光パターン。文字ではなく棒・輪・山形の抽象模様で描く。
void AddSignPattern(std::vector<VERTEX3D>& glow, const VECTOR& center,
                    const VECTOR& right, const VECTOR& normal,
                    float halfWidth, float halfHeight, int pattern,
                    const COLOR_U8& color, const Palette& palette,
                    std::uint32_t seed)
{
    const VECTOR up = VGet(0.0f, 1.0f, 0.0f);
    const auto localPoint = [&](float along, float vertical) {
        return VAdd(center, VAdd(VScale(right, along),
                                 VAdd(VScale(up, vertical),
                                      VScale(normal, 0.04f))));
    };
    if (pattern == 0) {
        // 横棒の積み重ね。遠くでは文字の行のように見える。
        constexpr int kRows = 7;
        for (int row = 0; row < kRows; ++row) {
            const float y = halfHeight * (0.78f - row * 0.26f);
            float cursor = -halfWidth * 0.82f;
            const int bars = 2 + static_cast<int>(Hash01(seed + row * 3u) * 3.0f);
            for (int bar = 0; bar < bars; ++bar) {
                const float barHalf = HashRange(
                    seed + static_cast<std::uint32_t>(row * 17 + bar), 0.3f, 0.85f);
                if (cursor + barHalf * 2.0f > halfWidth * 0.9f) {
                    break;
                }
                const COLOR_U8 barColor =
                    (Hash01(seed + 100u + row * 7u + bar) > 0.78f)
                        ? palette.gold
                        : color;
                AddFaceQuad(glow, localPoint(cursor + barHalf, y), right, up,
                            barHalf, 0.16f, barColor);
                cursor += barHalf * 2.0f + 0.42f;
            }
        }
    } else if (pattern == 1) {
        // 輪と横棒。ロゴのような記号として読める。
        const float radius = std::min(halfWidth, halfHeight) * 0.72f;
        constexpr int kSegments = 28;
        for (int i = 0; i < kSegments; ++i) {
            const float angle0 = DX_PI_F * 2.0f * i / kSegments;
            const float angle1 = DX_PI_F * 2.0f * (i + 1) / kSegments;
            AddQuad(glow,
                    localPoint(std::cos(angle0) * radius * 0.82f,
                               std::sin(angle0) * radius * 0.82f + halfHeight * 0.18f),
                    localPoint(std::cos(angle1) * radius * 0.82f,
                               std::sin(angle1) * radius * 0.82f + halfHeight * 0.18f),
                    localPoint(std::cos(angle1) * radius,
                               std::sin(angle1) * radius + halfHeight * 0.18f),
                    localPoint(std::cos(angle0) * radius,
                               std::sin(angle0) * radius + halfHeight * 0.18f),
                    normal, color);
        }
        AddFaceQuad(glow, localPoint(0.0f, halfHeight * 0.18f), right, up,
                    radius * 0.34f, radius * 0.34f, palette.gold);
        AddFaceQuad(glow, localPoint(0.0f, -halfHeight * 0.68f), right, up,
                    halfWidth * 0.72f, 0.17f, color);
        AddFaceQuad(glow, localPoint(0.0f, -halfHeight * 0.86f), right, up,
                    halfWidth * 0.45f, 0.13f, ScaleColor(color, 0.7f));
    } else {
        // 山形の繰り返しと縦棒。矢印の看板のような流れを作る。
        for (int row = 0; row < 4; ++row) {
            const float y = halfHeight * (0.62f - row * 0.42f);
            const COLOR_U8 chevronColor = (row == 1) ? palette.gold : color;
            VECTOR widthDirection = VCross(
                VSub(localPoint(0.0f, y + halfHeight * 0.2f),
                     localPoint(-halfWidth * 0.7f, y - halfHeight * 0.14f)),
                normal);
            widthDirection =
                VScale(widthDirection, 1.0f / VSize(widthDirection));
            AddSegmentQuad(glow, localPoint(-halfWidth * 0.7f, y - halfHeight * 0.14f),
                           localPoint(0.0f, y + halfHeight * 0.2f), widthDirection,
                           0.17f, chevronColor, chevronColor);
            AddSegmentQuad(glow, localPoint(0.0f, y + halfHeight * 0.2f),
                           localPoint(halfWidth * 0.7f, y - halfHeight * 0.14f),
                           widthDirection, 0.17f, chevronColor, chevronColor);
        }
    }
}

/// @brief ビル1棟の本体・窓明かり・看板・アンテナを組み立てる。
void BuildTower(float elapsedSeconds, const Palette& palette, const Tower& tower,
                int index, bool isFar, std::vector<VERTEX3D>& opaque,
                std::vector<VERTEX3D>& glow)
{
    const std::uint32_t seed = 40000u + static_cast<std::uint32_t>(index) * 101u +
                               (isFar ? 500000u : 0u);
    const float halfWidth = tower.width * 0.5f;
    const float halfDepth = tower.depth * 0.5f;
    const COLOR_U8 bodyColor = ScaleColor(isFar ? palette.towerFar : palette.tower,
                                          HashRange(seed, 0.85f, 1.2f));
    AddBox(opaque, VGet(tower.x - halfWidth, 0.0f, tower.z - halfDepth),
           VGet(tower.x + halfWidth, tower.height, tower.z + halfDepth), bodyColor);
    // 屋上の天板と設備箱。輪郭に段差を作る。
    AddBox(opaque, VGet(tower.x - halfWidth - 0.3f, tower.height,
                        tower.z - halfDepth - 0.3f),
           VGet(tower.x + halfWidth + 0.3f, tower.height + 0.55f,
                tower.z + halfDepth + 0.3f),
           ScaleColor(bodyColor, 1.35f));
    if (Hash01(seed + 1u) > 0.35f) {
        const float equipmentHalf = halfWidth * HashRange(seed + 2u, 0.3f, 0.5f);
        AddBox(opaque,
               VGet(tower.x - equipmentHalf, tower.height + 0.55f,
                    tower.z - equipmentHalf),
               VGet(tower.x + equipmentHalf, tower.height + HashRange(seed + 3u, 1.6f, 3.2f),
                    tower.z + equipmentHalf),
               ScaleColor(bodyColor, 1.15f));
    }

    const COLOR_U8 signColor = (index % 3 == 0)
                                   ? palette.gold
                                   : ((index % 2 == 0) ? palette.cyan : palette.magenta);
    // 屋上縁の発光。霧の中でもビルの頭が分かる。
    if (!isFar) {
        const COLOR_U8 roofLine = ScaleColor(signColor, 0.5f);
        const float roofY = tower.height + 0.58f;
        AddFlatSegment(glow, VGet(tower.x - halfWidth, roofY, tower.z - halfDepth),
                       VGet(tower.x + halfWidth, roofY, tower.z - halfDepth), 0.09f,
                       roofLine, roofLine);
        AddFlatSegment(glow, VGet(tower.x - halfWidth, roofY, tower.z + halfDepth),
                       VGet(tower.x + halfWidth, roofY, tower.z + halfDepth), 0.09f,
                       roofLine, roofLine);
        AddFlatSegment(glow, VGet(tower.x - halfWidth, roofY, tower.z - halfDepth),
                       VGet(tower.x - halfWidth, roofY, tower.z + halfDepth), 0.09f,
                       roofLine, roofLine);
        AddFlatSegment(glow, VGet(tower.x + halfWidth, roofY, tower.z - halfDepth),
                       VGet(tower.x + halfWidth, roofY, tower.z + halfDepth), 0.09f,
                       roofLine, roofLine);
    }

    // アリーナを向く2面へ窓明かりを並べる。点灯は決定的に決める。
    const VECTOR faceNormals[2] = {
        VGet(tower.x > 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f),
        VGet(0.0f, 0.0f, tower.z > 0.0f ? -1.0f : 1.0f),
    };
    for (int face = 0; face < 2; ++face) {
        const VECTOR normal = faceNormals[face];
        const VECTOR right = VGet(-normal.z, 0.0f, normal.x);
        const float faceHalf = (normal.x != 0.0f) ? halfDepth : halfWidth;
        const float faceDistance = (normal.x != 0.0f) ? halfWidth : halfDepth;
        const float columnSpacing = isFar ? 2.6f : 1.55f;
        const float rowSpacing = isFar ? 3.2f : 2.05f;
        const int columns = std::max(2, static_cast<int>(faceHalf * 2.0f / columnSpacing));
        const int rows = std::max(3, static_cast<int>((tower.height - 5.0f) / rowSpacing));
        for (int row = 0; row < rows; ++row) {
            for (int column = 0; column < columns; ++column) {
                const std::uint32_t windowSeed =
                    seed + static_cast<std::uint32_t>(face * 10000 + row * 131 + column * 17);
                if (Hash01(windowSeed) > (isFar ? 0.30f : 0.44f)) {
                    continue;
                }
                const float along =
                    -faceHalf + (column + 0.5f) * (faceHalf * 2.0f / columns);
                const float y = 3.2f + row * rowSpacing;
                const VECTOR center = VAdd(
                    VGet(tower.x, y, tower.z),
                    VAdd(VScale(normal, faceDistance + 0.06f),
                         VScale(right, along)));
                const float colorRate = Hash01(windowSeed + 1u);
                COLOR_U8 windowColor = (colorRate < 0.62f)
                                           ? MakeColor(255, 196, 110)
                                           : ((colorRate < 0.88f)
                                                  ? MakeColor(120, 235, 215)
                                                  : MakeColor(255, 92, 58));
                float brightness = HashRange(windowSeed + 2u, 0.30f, 0.95f) *
                                   (isFar ? 0.7f : 1.0f);
                // まれに瞬く窓。街の生活感を出すが、頻度は低く抑える。
                if (Hash01(windowSeed + 3u) > 0.965f) {
                    brightness *= 0.55f + 0.45f * std::sin(
                        elapsedSeconds * 6.0f + Hash01(windowSeed + 4u) * 6.28f);
                }
                AddFaceQuad(glow, center, right, VGet(0.0f, 1.0f, 0.0f),
                            isFar ? 0.42f : 0.30f, isFar ? 0.55f : 0.40f,
                            ScaleColor(windowColor, brightness));
            }
        }
    }

    if (!isFar) {
        // 看板は中心へ最も向く面へ付ける。裏板で窓明かりを隠し、模様を際立たせる。
        const bool useXFace = std::abs(tower.x) > std::abs(tower.z);
        const VECTOR normal = useXFace ? faceNormals[0] : faceNormals[1];
        const VECTOR right = VGet(-normal.z, 0.0f, normal.x);
        const float faceHalf = useXFace ? halfDepth : halfWidth;
        const float faceDistance = useXFace ? halfWidth : halfDepth;
        const float signHalfWidth = std::min(faceHalf * 0.62f, 3.1f);
        const float signHalfHeight = std::min(tower.height * 0.19f, 6.5f);
        const VECTOR signCenter = VAdd(
            VGet(tower.x, tower.height * 0.58f, tower.z),
            VScale(normal, faceDistance + 0.22f));
        AddFaceQuad(opaque, signCenter, right, VGet(0.0f, 1.0f, 0.0f),
                    signHalfWidth + 0.35f, signHalfHeight + 0.35f,
                    MakeColor(14, 9, 8));
        const float signPulse =
            0.88f + 0.12f * std::sin(elapsedSeconds * 3.1f + index * 2.0f);
        // 看板の枠。
        const COLOR_U8 frameColor = ScaleColor(signColor, 0.8f * signPulse);
        const auto framePoint = [&](float along, float vertical) {
            return VAdd(signCenter,
                        VAdd(VScale(right, along),
                             VAdd(VGet(0.0f, vertical, 0.0f),
                                  VScale(normal, 0.05f))));
        };
        const float frameHalfWidth = signHalfWidth + 0.35f;
        const float frameHalfHeight = signHalfHeight + 0.35f;
        AddSegmentQuad(glow, framePoint(-frameHalfWidth, -frameHalfHeight),
                       framePoint(frameHalfWidth, -frameHalfHeight),
                       VGet(0.0f, 1.0f, 0.0f), 0.07f, frameColor, frameColor);
        AddSegmentQuad(glow, framePoint(-frameHalfWidth, frameHalfHeight),
                       framePoint(frameHalfWidth, frameHalfHeight),
                       VGet(0.0f, 1.0f, 0.0f), 0.07f, frameColor, frameColor);
        AddSegmentQuad(glow, framePoint(-frameHalfWidth, -frameHalfHeight),
                       framePoint(-frameHalfWidth, frameHalfHeight), right, 0.07f,
                       frameColor, frameColor);
        AddSegmentQuad(glow, framePoint(frameHalfWidth, -frameHalfHeight),
                       framePoint(frameHalfWidth, frameHalfHeight), right, 0.07f,
                       frameColor, frameColor);
        AddSignPattern(glow, signCenter, right, normal, signHalfWidth,
                       signHalfHeight, index % 3,
                       ScaleColor(signColor, signPulse), palette, seed + 777u);
        // 反対側の面には横長の帯看板を付ける。
        const VECTOR bandNormal = useXFace ? faceNormals[1] : faceNormals[0];
        const VECTOR bandRight = VGet(-bandNormal.z, 0.0f, bandNormal.x);
        const float bandFaceHalf = useXFace ? halfWidth : halfDepth;
        const float bandDistance = useXFace ? halfDepth : halfWidth;
        const VECTOR bandCenter = VAdd(
            VGet(tower.x, tower.height * 0.84f, tower.z),
            VScale(bandNormal, bandDistance + 0.14f));
        AddFaceQuad(opaque, bandCenter, bandRight, VGet(0.0f, 1.0f, 0.0f),
                    bandFaceHalf * 0.8f, 0.85f, MakeColor(14, 9, 8));
        float cursor = -bandFaceHalf * 0.72f;
        for (int bar = 0; bar < 6; ++bar) {
            const float barHalf = HashRange(seed + 900u + bar * 13u, 0.35f, 0.9f);
            if (cursor + barHalf * 2.0f > bandFaceHalf * 0.78f) {
                break;
            }
            AddFaceQuad(glow,
                        VAdd(bandCenter,
                             VAdd(VScale(bandRight, cursor + barHalf),
                                  VScale(bandNormal, 0.05f))),
                        bandRight, VGet(0.0f, 1.0f, 0.0f), barHalf, 0.3f,
                        ScaleColor(signColor, 0.9f * signPulse));
            cursor += barHalf * 2.0f + 0.5f;
        }
    }

    // アンテナと航空障害灯風の標識。遠景の輪郭に高さの差を作る。
    if (Hash01(seed + 5u) > 0.45f) {
        const float antennaHeight = HashRange(seed + 6u, 4.0f, 8.0f);
        AddBox(opaque, VGet(tower.x - 0.09f, tower.height, tower.z - 0.09f),
               VGet(tower.x + 0.09f, tower.height + antennaHeight, tower.z + 0.09f),
               ScaleColor(bodyColor, 1.5f));
        const float beaconPulse =
            0.35f + 0.65f * std::max(0.0f, std::sin(elapsedSeconds * 1.8f +
                                                     Hash01(seed + 7u) * 6.28f));
        AddFlatDisc(glow, tower.x, tower.height + antennaHeight + 0.15f, tower.z,
                    1.5f, ScaleColor(palette.magenta, 0.55f * beaconPulse),
                    MakeColor(0, 0, 0), 16);
    }
}

/// @brief アリーナ外の地面・街路・ビル群を組み立てる。
void BuildSkyline(float elapsedSeconds, const Palette& palette,
                  std::vector<VERTEX3D>& opaque, std::vector<VERTEX3D>& glow)
{
    // 外側の地面。壁の外が虚空にならないよう、霧の先まで敷く。
    AddFlatQuad(opaque, 0.0f, 0.0f, 150.0f, 150.0f, -0.18f,
                MakeColor(22, 17, 14));
    // アリーナを囲む環状路と、その縁の淡い発光。
    const float roadHalf = Arena::kHalfSize + 9.0f;
    AddFlatQuad(opaque, 0.0f, roadHalf, roadHalf + 3.0f, 3.0f, -0.1f,
                MakeColor(28, 22, 19));
    AddFlatQuad(opaque, 0.0f, -roadHalf, roadHalf + 3.0f, 3.0f, -0.1f,
                MakeColor(28, 22, 19));
    AddFlatQuad(opaque, roadHalf, 0.0f, 3.0f, roadHalf - 3.0f, -0.1f,
                MakeColor(28, 22, 19));
    AddFlatQuad(opaque, -roadHalf, 0.0f, 3.0f, roadHalf - 3.0f, -0.1f,
                MakeColor(28, 22, 19));
    const COLOR_U8 roadLine = ScaleColor(palette.cyan, 0.22f);
    const float roadEdge = roadHalf + 3.0f;
    AddFlatSegment(glow, VGet(-roadEdge, -0.04f, roadEdge),
                   VGet(roadEdge, -0.04f, roadEdge), 0.07f, roadLine, roadLine);
    AddFlatSegment(glow, VGet(-roadEdge, -0.04f, -roadEdge),
                   VGet(roadEdge, -0.04f, -roadEdge), 0.07f, roadLine, roadLine);
    AddFlatSegment(glow, VGet(roadEdge, -0.04f, -roadEdge),
                   VGet(roadEdge, -0.04f, roadEdge), 0.07f, roadLine, roadLine);
    AddFlatSegment(glow, VGet(-roadEdge, -0.04f, -roadEdge),
                   VGet(-roadEdge, -0.04f, roadEdge), 0.07f, roadLine, roadLine);
    // 放射状の街路の明かり。壁の外へ奥行きを伸ばす。
    for (int i = 0; i < 28; ++i) {
        const std::uint32_t seed = 60000u + static_cast<std::uint32_t>(i) * 23u;
        const float angle = DX_PI_F * 2.0f * i / 28 + HashRange(seed, -0.05f, 0.05f);
        const float startRadius = Arena::kHalfSize + 13.0f;
        const float endRadius = HashRange(seed + 1u, 78.0f, 118.0f);
        const COLOR_U8 streetColor = ScaleColor(
            (i % 3 == 0) ? palette.gold : palette.cyan, 0.13f);
        AddFlatSegment(glow,
                       VGet(std::cos(angle) * startRadius, -0.05f,
                            std::sin(angle) * startRadius),
                       VGet(std::cos(angle) * endRadius, -0.05f,
                            std::sin(angle) * endRadius),
                       HashRange(seed + 2u, 0.14f, 0.3f), streetColor,
                       MakeColor(0, 0, 0));
    }

    // 近景のビル群。既存の配置を土台に奥行きと高さの差を付ける。
    constexpr std::array<Tower, 10> kTowers = {{
        {-58.0f, 48.0f, 12.0f, 10.0f, 42.0f}, {-34.0f, 62.0f, 9.0f, 9.0f, 30.0f},
        {-8.0f, 70.0f, 14.0f, 11.0f, 52.0f},  {24.0f, 64.0f, 10.0f, 9.0f, 36.0f},
        {56.0f, 46.0f, 13.0f, 11.0f, 46.0f},  {66.0f, 8.0f, 10.0f, 10.0f, 32.0f},
        {58.0f, -42.0f, 12.0f, 10.0f, 40.0f}, {22.0f, -66.0f, 11.0f, 9.0f, 34.0f},
        {-18.0f, -70.0f, 15.0f, 12.0f, 50.0f}, {-62.0f, -36.0f, 10.0f, 10.0f, 30.0f},
    }};
    for (std::size_t i = 0; i < kTowers.size(); ++i) {
        BuildTower(elapsedSeconds, palette, kTowers[i], static_cast<int>(i),
                   false, opaque, glow);
    }
    // 遠景のシルエット。霧で沈め、空との境界に奥行きを作る。
    constexpr std::array<Tower, 12> kFarTowers = {{
        {-96.0f, 72.0f, 18.0f, 15.0f, 66.0f}, {-58.0f, 104.0f, 15.0f, 13.0f, 52.0f},
        {-12.0f, 116.0f, 20.0f, 16.0f, 78.0f}, {42.0f, 106.0f, 16.0f, 14.0f, 58.0f},
        {92.0f, 78.0f, 18.0f, 15.0f, 70.0f},  {116.0f, 24.0f, 15.0f, 13.0f, 54.0f},
        {104.0f, -52.0f, 19.0f, 15.0f, 68.0f}, {56.0f, -102.0f, 16.0f, 13.0f, 56.0f},
        {2.0f, -118.0f, 21.0f, 16.0f, 82.0f},  {-54.0f, -104.0f, 15.0f, 13.0f, 60.0f},
        {-102.0f, -62.0f, 18.0f, 14.0f, 64.0f}, {-118.0f, 8.0f, 15.0f, 13.0f, 50.0f},
    }};
    for (std::size_t i = 0; i < kFarTowers.size(); ++i) {
        BuildTower(elapsedSeconds, palette, kFarTowers[i], static_cast<int>(i),
                   true, opaque, glow);
    }

    // 遠くのサーチライト。ゆっくり首を振り、空に動きを作る。
    const VECTOR searchOrigins[2] = {VGet(-12.0f, 80.0f, 116.0f),
                                     VGet(2.0f, 84.0f, -118.0f)};
    for (int i = 0; i < 2; ++i) {
        const float azimuth =
            std::sin(elapsedSeconds * 0.07f + i * 2.4f) * 0.9f + i * DX_PI_F;
        VECTOR direction = VGet(std::cos(azimuth) * 0.72f, 0.62f,
                                std::sin(azimuth) * 0.72f);
        direction = VScale(direction, 1.0f / VSize(direction));
        const VECTOR tip = VAdd(searchOrigins[i], VScale(direction, 95.0f));
        VECTOR widthDirection = VCross(direction, VGet(0.0f, 1.0f, 0.0f));
        widthDirection = VScale(widthDirection, 1.0f / VSize(widthDirection));
        const COLOR_U8 beamColor = ScaleColor(
            i == 0 ? palette.cyan : palette.magenta, 0.10f);
        // 帯の幅を先で広げるため、始点と終点で幅を変えた四角形にする。
        AddQuadGradient(
            glow, VSub(searchOrigins[i], VScale(widthDirection, 0.7f)), beamColor,
            VAdd(searchOrigins[i], VScale(widthDirection, 0.7f)), beamColor,
            VAdd(tip, VScale(widthDirection, 6.0f)), MakeColor(0, 0, 0),
            VSub(tip, VScale(widthDirection, 6.0f)), MakeColor(0, 0, 0),
            VCross(direction, widthDirection));
    }
}

/// @brief 浮遊する塵・火花・地表の靄・中央上空の輪を組み立てる。
void BuildAtmosphere(float elapsedSeconds, const Palette& palette,
                     std::vector<VERTEX3D>& glow)
{
    const float halfSize = Arena::kHalfSize;
    // 地表の靄。大きな淡い円盤を重ね、床の光を空気へ滲ませる。
    for (int i = 0; i < 7; ++i) {
        const std::uint32_t seed = 70000u + static_cast<std::uint32_t>(i) * 41u;
        const float drift = std::sin(elapsedSeconds * 0.05f + i * 1.7f) * 3.0f;
        const float x = HashRange(seed, -24.0f, 24.0f) + drift;
        const float z = HashRange(seed + 1u, -24.0f, 24.0f);
        const COLOR_U8 haze = ScaleColor(i % 2 == 0 ? palette.cyan : palette.magenta,
                                         0.045f);
        AddFlatDisc(glow, x, 0.35f + i * 0.14f, z,
                    HashRange(seed + 2u, 6.0f, 10.5f), haze, MakeColor(0, 0, 0),
                    28);
    }

    // 塵。決定的な初期位置の周りを漂わせ、毎フレームの確保なしで動かす。
    constexpr int kDustCount = 110;
    for (int i = 0; i < kDustCount; ++i) {
        const std::uint32_t seed = 80000u + static_cast<std::uint32_t>(i) * 53u;
        const float baseX = HashRange(seed, -halfSize + 2.0f, halfSize - 2.0f);
        const float baseZ = HashRange(seed + 1u, -halfSize + 2.0f, halfSize - 2.0f);
        const float baseY = HashRange(seed + 2u, 0.4f, 6.5f);
        const float phase = Hash01(seed + 3u) * DX_PI_F * 2.0f;
        const float speed = HashRange(seed + 4u, 0.25f, 0.7f);
        const VECTOR center = VGet(
            baseX + std::sin(elapsedSeconds * speed + phase) * 1.3f,
            baseY + std::sin(elapsedSeconds * speed * 0.7f + phase * 1.7f) * 0.45f,
            baseZ + std::cos(elapsedSeconds * speed * 0.85f + phase) * 1.3f);
        const float twinkle =
            0.45f + 0.55f * (0.5f + 0.5f * std::sin(elapsedSeconds * 1.9f + phase * 3.0f));
        const COLOR_U8 dustColor = ScaleColor(
            Hash01(seed + 5u) > 0.72f ? palette.gold : MakeColor(235, 205, 175),
            0.46f * twinkle);
        const float size = HashRange(seed + 6u, 0.05f, 0.11f);
        // 交差する2枚で、どの方向から見ても点として拾えるようにする。
        AddFaceQuad(glow, center, VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                    size, size, dustColor);
        AddFaceQuad(glow, center, VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 1.0f, 0.0f),
                    size, size, dustColor);
    }

    // 火花。柱や壁際から立ち上り、上下端で消える。
    constexpr int kSparkCount = 30;
    for (int i = 0; i < kSparkCount && !Obstacles().empty(); ++i) {
        const std::uint32_t seed = 90000u + static_cast<std::uint32_t>(i) * 61u;
        const Obstacle& obstacle =
            Obstacles()[static_cast<std::size_t>(
                            Hash01(seed) * Obstacles().size()) %
                        Obstacles().size()];
        const float angle = Hash01(seed + 1u) * DX_PI_F * 2.0f;
        const float radius = obstacle.halfWidth + HashRange(seed + 2u, 0.5f, 1.6f);
        const float riseHeight = HashRange(seed + 3u, 2.5f, 5.5f);
        const float cycle = std::fmod(
            Hash01(seed + 4u) + elapsedSeconds * HashRange(seed + 5u, 0.08f, 0.16f),
            1.0f);
        const float fade = std::sin(cycle * DX_PI_F);
        const VECTOR center = VGet(
            obstacle.centerX + std::cos(angle) * radius +
                std::sin(elapsedSeconds * 2.0f + i) * 0.18f * cycle,
            0.25f + cycle * riseHeight,
            obstacle.centerZ + std::sin(angle) * radius);
        const COLOR_U8 sparkColor =
            ScaleColor(MakeColor(255, 178, 80), 0.9f * fade);
        AddFaceQuad(glow, center, VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                    0.028f, 0.13f, sparkColor);
        AddFaceQuad(glow, center, VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 1.0f, 0.0f),
                    0.028f, 0.13f, sparkColor);
    }

    // 中央上空の輪。戦闘の邪魔にならない高さでゆっくり回し、中心を示す。
    const float ringY = 12.5f + std::sin(elapsedSeconds * 0.5f) * 0.35f;
    AddFlatRing(glow, 0.0f, ringY, 0.0f, 4.85f, 5.0f,
                ScaleColor(palette.cyan, 0.42f), ScaleColor(palette.cyan, 0.2f),
                64, 4, elapsedSeconds * 0.12f);
    AddFlatRing(glow, 0.0f, ringY + 0.55f, 0.0f, 3.35f, 3.45f,
                ScaleColor(palette.magenta, 0.38f),
                ScaleColor(palette.magenta, 0.18f), 48, 3,
                -elapsedSeconds * 0.17f);
    // 輪から床へ落ちる淡い光の筒。中央サークルと上空をつなぐ。
    AddLightBeam(glow, 0.0f, 0.0f, 0.1f, ringY, 2.6f, 3.4f,
                 ScaleColor(palette.magenta, 0.05f));
}

/// @brief 工業施設としての作り込みを重ねる。
/// @details 配管・ケーブル・格子・リベット・錆・警告標識・蒸気・非常灯で、
///          箱を並べただけの見た目にしない。張り出しは小さく抑え、
///          当たり判定と経路探索には一切触れない。
///          追加分はおおよそ6千〜9千三角形で、固定配置と決定的な
///          疑似乱数だけを使うため毎フレームの確保は無い。
void BuildIndustrialDetails(float elapsedSeconds, const Palette& palette,
                            std::vector<VERTEX3D>& opaque,
                            std::vector<VERTEX3D>& glow)
{
    const float halfSize = Arena::kHalfSize;
    const COLOR_U8 rustPipe = MakeColor(112, 72, 52);
    const COLOR_U8 darkPipe = MakeColor(62, 58, 56);
    const COLOR_U8 tealPipe = MakeColor(38, 92, 88);
    const WallSide sides[4] = {
        {VGet(0.0f, 0.0f, halfSize), VGet(1.0f, 0.0f, 0.0f),
         VGet(0.0f, 0.0f, -1.0f), palette.magenta},
        {VGet(0.0f, 0.0f, -halfSize), VGet(-1.0f, 0.0f, 0.0f),
         VGet(0.0f, 0.0f, 1.0f), palette.magenta},
        {VGet(halfSize, 0.0f, 0.0f), VGet(0.0f, 0.0f, -1.0f),
         VGet(-1.0f, 0.0f, 0.0f), palette.cyan},
        {VGet(-halfSize, 0.0f, 0.0f), VGet(0.0f, 0.0f, 1.0f),
         VGet(1.0f, 0.0f, 0.0f), palette.cyan},
    };

    for (int sideIndex = 0; sideIndex < 4; ++sideIndex) {
        const WallSide& side = sides[sideIndex];
        // 壁際を走る主配管と細い副配管。継ぎ手と支持金具で区切る。
        AddPipe(opaque, WallPoint(side, -halfSize + 0.6f, 0.30f, 5.18f),
                WallPoint(side, halfSize - 0.6f, 0.30f, 5.18f), 0.15f,
                rustPipe);
        AddPipe(opaque, WallPoint(side, -halfSize + 0.6f, 0.22f, 4.86f),
                WallPoint(side, halfSize - 0.6f, 0.22f, 4.86f), 0.075f,
                sideIndex % 2 == 0 ? tealPipe : darkPipe);
        for (float along = -25.5f; along <= 25.5f; along += 8.5f) {
            const VECTOR bracketTop = WallPoint(side, along, 0.05f, 5.48f);
            const VECTOR bracketBottom = WallPoint(side, along, 0.34f, 5.02f);
            AddSegmentQuad(opaque, bracketTop, bracketBottom, side.tangent,
                           0.055f, ScaleColor(palette.metalDark, 1.7f),
                           ScaleColor(palette.metalDark, 1.2f));
            AddRustStreak(glow, WallPoint(side, along + 0.35f, 0.045f, 4.78f),
                          side.tangent, 0.16f, 2.3f, 0.20f);
        }
        // 縦配管、曲がり、バルブ、接続箱。壁面の区画ごとに役割を変える。
        for (int bay = 0; bay < 4; ++bay) {
            const float along = -21.25f + bay * 14.17f +
                                (sideIndex % 2 == 0 ? 0.0f : 3.4f);
            const VECTOR top = WallPoint(side, along, 0.30f, 5.18f);
            const VECTOR bottom = WallPoint(side, along, 0.30f, 1.05f);
            AddPipe(opaque, bottom, top, 0.11f,
                    bay % 2 == 0 ? rustPipe : darkPipe);
            AddPipeJoint(opaque, top, 0.17f, rustPipe);
            AddPipe(opaque, bottom,
                    WallPoint(side, along, 0.85f, 0.42f), 0.09f, darkPipe);
            if (bay % 2 == 0) {
                AddValveWheel(
                    opaque, WallPoint(side, along + 0.42f, 0.52f, 1.72f),
                    side.tangent, side.inward, 0.34f,
                    MakeColor(150, 48, 34));
            }
            const VECTOR boxCenter = WallPoint(side, along - 1.15f, 0.20f, 2.35f);
            AddWallBox(opaque, side, along - 1.65f, along - 0.65f, 0.02f, 0.38f,
                       1.85f, 2.85f, ScaleColor(palette.metalDark, 1.25f));
            AddFaceQuad(opaque, VAdd(boxCenter, VScale(side.inward, 0.20f)),
                        side.tangent, VGet(0.0f, 1.0f, 0.0f), 0.38f, 0.38f,
                        ScaleColor(palette.wallPanel, 0.82f));
            AddRivetsFace(opaque, VAdd(boxCenter, VScale(side.inward, 0.21f)),
                          side.tangent, side.inward, 0.38f, 0.38f,
                          MakeColor(165, 142, 118));
            const float lampBlink =
                Hash01(110000u + sideIndex * 100u + bay * 13u) > 0.72f
                    ? (std::sin(elapsedSeconds * 7.0f + bay * 2.1f) > 0.25f
                           ? 1.0f : 0.12f)
                    : 0.72f + 0.28f * std::sin(elapsedSeconds * 2.0f + bay);
            AddFaceQuad(glow,
                        VAdd(boxCenter, VAdd(VScale(side.inward, 0.23f),
                                             VGet(0.0f, 0.24f, 0.0f))),
                        side.tangent, VGet(0.0f, 1.0f, 0.0f), 0.16f, 0.045f,
                        ScaleColor(bay % 2 == 0 ? palette.magenta : palette.cyan,
                                   lampBlink));
            AddCable(opaque, VAdd(boxCenter, VGet(0.0f, 0.5f, 0.0f)),
                     WallPoint(side, along, 0.30f, 4.55f), 0.34f, 0.035f,
                     MakeColor(18, 16, 15));
        }
        // 付け柱の間を渡るケーブル。垂れ具合を変えて単調さを消す。
        for (int span = 0; span < 6; ++span) {
            const float fromAlong = -25.5f + span * 8.5f;
            AddCable(opaque, WallPoint(side, fromAlong, 0.42f, 5.62f),
                     WallPoint(side, fromAlong + 8.5f, 0.42f, 5.62f),
                     0.55f + 0.18f * (span % 3), 0.032f,
                     MakeColor(16, 14, 13));
            if (span % 2 == 0) {
                AddCable(opaque, WallPoint(side, fromAlong, 0.36f, 5.42f),
                         WallPoint(side, fromAlong + 8.5f, 0.36f, 5.42f),
                         0.38f, 0.022f, MakeColor(42, 34, 30));
            }
        }
        // 換気口、警告標識、壊れた発光帯、回転する非常灯。
        for (int panel = 0; panel < 8; ++panel) {
            const float along = -halfSize + (panel + 0.5f) * 8.5f;
            if (panel % 2 == 0) {
                AddGrateFace(opaque, WallPoint(side, along - 1.7f, 0.06f, 1.72f),
                             side.tangent, side.inward, 1.05f, 0.62f, palette);
            }
            if (panel % 3 == 1) {
                const float flicker =
                    std::sin(elapsedSeconds * 9.0f + panel * 2.7f +
                              sideIndex) > -0.72f ? 1.0f : 0.18f;
                AddWarningSign(opaque, glow,
                               WallPoint(side, along + 1.55f, 0.07f, 2.55f),
                               side.tangent, side.inward, 1.0f, flicker,
                               palette);
            }
            if ((panel + sideIndex) % 4 == 2) {
                // 切れた非常灯の区間。暗い板で発光帯を欠けさせる。
                AddFaceQuad(opaque, WallPoint(side, along, 0.085f, 5.71f),
                            side.tangent, VGet(0.0f, 1.0f, 0.0f), 1.35f,
                            0.16f, MakeColor(28, 20, 18));
            }
            AddRustStreak(glow, WallPoint(side, along + 2.6f, 0.045f, 4.65f),
                          side.tangent, 0.10f, 3.1f, 0.13f);
        }
        for (int beacon = 0; beacon < 3; ++beacon) {
            const float along = -17.0f + beacon * 17.0f;
            const VECTOR base = WallPoint(side, along, 0.48f, 5.92f);
            AddPipe(opaque, VSub(base, VGet(0.0f, 0.28f, 0.0f)), base, 0.09f,
                    darkPipe, false);
            const float sweep = elapsedSeconds * 1.9f + beacon * 2.1f +
                                sideIndex * 1.3f;
            const VECTOR beamDirection = VAdd(
                VScale(side.tangent, std::cos(sweep)),
                VScale(side.inward, 0.55f + 0.45f * std::sin(sweep)));
            const VECTOR tip = VAdd(base, VAdd(VScale(beamDirection, 7.5f),
                                               VGet(0.0f, -1.5f, 0.0f)));
            AddQuadGradient(glow, base, ScaleColor(palette.magenta, 0.34f),
                            base, ScaleColor(palette.magenta, 0.34f),
                            VAdd(tip, VScale(side.tangent, 1.5f)),
                            MakeColor(0, 0, 0),
                            VSub(tip, VScale(side.tangent, 1.5f)),
                            MakeColor(0, 0, 0), side.inward);
            AddFaceQuad(glow, base, side.tangent, VGet(0.0f, 1.0f, 0.0f),
                        0.17f, 0.17f, ScaleColor(palette.magenta, 1.0f));
        }
        // 壁際の蒸気。格子の近くからだけ出し、視界全体を白くしない。
        AddSteamVent(glow, WallPoint(side, -12.75f, 0.75f, 0.25f),
                     elapsedSeconds, 120000u + sideIndex * 1000u, 0.9f);
        AddSteamVent(glow, WallPoint(side, 21.25f, 0.75f, 0.25f),
                     elapsedSeconds, 121000u + sideIndex * 1000u, 0.75f);
    }

    // 床の排水溝。溝、縁の金属、格子の桟、汚れた水の反射で作る。
    for (int sideIndex = 0; sideIndex < 4; ++sideIndex) {
        const WallSide& side = sides[sideIndex];
        const VECTOR channelCenter = WallPoint(side, 0.0f, 2.15f, 0.012f);
        const bool alongX = std::abs(side.tangent.x) > 0.5f;
        AddFlatQuad(opaque, channelCenter.x, channelCenter.z,
                    alongX ? halfSize - 1.2f : 0.42f,
                    alongX ? 0.42f : halfSize - 1.2f, 0.012f,
                    MakeColor(14, 12, 11));
        for (float along = -halfSize + 2.0f; along < halfSize - 1.0f;
             along += 0.82f) {
            const VECTOR grate = WallPoint(side, along, 2.15f, 0.025f);
            AddFlatQuad(opaque, grate.x, grate.z, alongX ? 0.07f : 0.40f,
                        alongX ? 0.40f : 0.07f, 0.025f,
                        ScaleColor(palette.metalDark, 1.65f));
        }
        const COLOR_U8 water = ScaleColor(
            sideIndex % 2 == 0 ? palette.magenta : palette.cyan, 0.10f);
        AddFlatSegment(glow, WallPoint(side, -halfSize + 2.0f, 2.15f, 0.03f),
                       WallPoint(side, halfSize - 2.0f, 2.15f, 0.03f), 0.16f,
                       water, water);
    }

    // 油だまり、焦げ跡、ひび。格子へ沿わない跡で床の使用感を出す。
    for (int i = 0; i < 26; ++i) {
        const std::uint32_t seed = 130000u + static_cast<std::uint32_t>(i) * 43u;
        const float x = HashRange(seed, -halfSize + 3.0f, halfSize - 3.0f);
        const float z = HashRange(seed + 1u, -halfSize + 3.0f, halfSize - 3.0f);
        const float radius = HashRange(seed + 2u, 0.7f, 1.9f);
        AddFlatDisc(opaque, x, 0.014f, z, radius, MakeColor(18, 15, 13),
                    MakeColor(30, 24, 20), 22);
        const COLOR_U8 sheen = ScaleColor(
            i % 3 == 0 ? palette.cyan : palette.magenta, 0.10f);
        AddFlatSegment(glow, VGet(x - radius * 0.7f, 0.02f, z),
                       VGet(x + radius * 0.7f, 0.02f, z + radius * 0.18f),
                       0.09f, sheen, MakeColor(0, 0, 0));
    }
    for (int i = 0; i < 34; ++i) {
        const std::uint32_t seed = 140000u + static_cast<std::uint32_t>(i) * 47u;
        VECTOR point = VGet(HashRange(seed, -halfSize + 2.0f, halfSize - 2.0f),
                            0.018f,
                            HashRange(seed + 1u, -halfSize + 2.0f,
                                      halfSize - 2.0f));
        float angle = Hash01(seed + 2u) * DX_PI_F * 2.0f;
        for (int branch = 0; branch < 4; ++branch) {
            const float length = HashRange(seed + 3u + branch, 0.45f, 1.15f);
            const VECTOR next = VGet(point.x + std::cos(angle) * length,
                                     0.018f,
                                     point.z + std::sin(angle) * length);
            AddFlatSegment(opaque, point, next, 0.028f, MakeColor(10, 9, 8),
                           MakeColor(10, 9, 8));
            point = next;
            angle += HashRange(seed + 10u + branch, -0.85f, 0.85f);
        }
    }
    // 中央へ向かう擦れた山形表示。警告色だが、中央の金円より弱くする。
    for (int i = 0; i < 8; ++i) {
        const float angle = DX_PI_F * 2.0f * i / 8.0f;
        const VECTOR direction = VGet(std::cos(angle), 0.0f, std::sin(angle));
        const VECTOR side = VGet(-direction.z, 0.0f, direction.x);
        const VECTOR tip = VScale(direction, 14.2f);
        const COLOR_U8 chevron = ScaleColor(palette.magenta, 0.30f);
        AddFlatSegment(glow, VAdd(VScale(direction, 16.0f),
                                  VAdd(VScale(side, -1.15f), VGet(0.0f, 0.02f, 0.0f))),
                       VAdd(tip, VGet(0.0f, 0.02f, 0.0f)), 0.11f, chevron,
                       chevron);
        AddFlatSegment(glow, VAdd(VScale(direction, 16.0f),
                                  VAdd(VScale(side, 1.15f), VGet(0.0f, 0.02f, 0.0f))),
                       VAdd(tip, VGet(0.0f, 0.02f, 0.0f)), 0.11f, chevron,
                       chevron);
    }

    // 柱と遮蔽物へ、配管・接続箱・格子・取っ手・錆を重ねる。
    const std::vector<Obstacle>& obstacles = Obstacles();
    for (std::size_t i = 0; i < obstacles.size(); ++i) {
        const Obstacle& obstacle = obstacles[i];
        const float signX = obstacle.centerX >= 0.0f ? 1.0f : -1.0f;
        const float signZ = obstacle.centerZ >= 0.0f ? 1.0f : -1.0f;
        if (obstacle.isPillar) {
            const VECTOR pipeBottom = VGet(
                obstacle.centerX + signX * (obstacle.halfWidth + 0.13f), 0.35f,
                obstacle.centerZ - obstacle.halfDepth * 0.45f);
            const VECTOR pipeTop = VGet(pipeBottom.x, obstacle.height - 0.75f,
                                        pipeBottom.z);
            AddPipe(opaque, pipeBottom, pipeTop, 0.09f,
                    i % 2 == 0 ? rustPipe : tealPipe);
            AddPipeJoint(opaque, pipeTop, 0.14f, rustPipe);
            AddCable(opaque, pipeTop,
                     VGet(signX * (halfSize - 0.35f), 5.65f, pipeTop.z),
                     0.85f, 0.03f, MakeColor(15, 13, 12));
            const VECTOR panelCenter = VGet(
                obstacle.centerX, obstacle.height * 0.52f,
                obstacle.centerZ - signZ * (obstacle.halfDepth + 0.045f));
            AddRivetsFace(opaque, panelCenter, VGet(1.0f, 0.0f, 0.0f),
                          VGet(0.0f, 0.0f, -signZ),
                          obstacle.halfWidth * 0.52f,
                          obstacle.height * 0.34f, MakeColor(160, 136, 112));
            AddRustStreak(glow,
                          VGet(obstacle.centerX + obstacle.halfWidth * 0.35f,
                               obstacle.height * 0.78f,
                               obstacle.centerZ -
                                   signZ * (obstacle.halfDepth + 0.055f)),
                          VGet(1.0f, 0.0f, 0.0f), 0.13f,
                          obstacle.height * 0.52f, 0.16f);
            if (i % 2 == 0) {
                AddGrateFace(opaque,
                             VGet(obstacle.centerX - signX *
                                      (obstacle.halfWidth + 0.045f),
                                  1.55f, obstacle.centerZ),
                             VGet(0.0f, 0.0f, 1.0f), VGet(-signX, 0.0f, 0.0f),
                             obstacle.halfDepth * 0.55f, 0.52f, palette);
                AddSteamVent(glow,
                             VGet(obstacle.centerX - signX *
                                      (obstacle.halfWidth + 0.65f),
                                  0.22f, obstacle.centerZ),
                             elapsedSeconds,
                             150000u + static_cast<std::uint32_t>(i) * 1000u,
                             0.65f);
            }
        } else {
            const bool alongX = obstacle.halfWidth > obstacle.halfDepth;
            const float longHalf = alongX ? obstacle.halfWidth : obstacle.halfDepth;
            const float shortHalf = alongX ? obstacle.halfDepth : obstacle.halfWidth;
            const VECTOR longDirection = alongX ? VGet(1.0f, 0.0f, 0.0f)
                                                : VGet(0.0f, 0.0f, 1.0f);
            const VECTOR shortDirection = alongX ? VGet(0.0f, 0.0f, 1.0f)
                                                 : VGet(1.0f, 0.0f, 0.0f);
            for (int face = -1; face <= 1; face += 2) {
                const VECTOR normal = VScale(shortDirection,
                                             static_cast<float>(face));
                const VECTOR center = VAdd(
                    VGet(obstacle.centerX, obstacle.height * 0.52f,
                         obstacle.centerZ),
                    VScale(normal, shortHalf + 0.045f));
                AddGrateFace(opaque, center, longDirection, normal,
                             longHalf * 0.42f, obstacle.height * 0.24f,
                             palette);
                AddRivetsFace(opaque, center, longDirection, normal,
                              longHalf * 0.78f, obstacle.height * 0.26f,
                              MakeColor(155, 132, 110));
                AddRustStreak(glow,
                              VAdd(center, VAdd(VScale(longDirection,
                                                       longHalf * 0.55f),
                                                VGet(0.0f, obstacle.height * 0.28f,
                                                     0.0f))),
                              longDirection, 0.09f, obstacle.height * 0.55f,
                              0.18f);
            }
            // 天板の取っ手。U字の配管で、置かれた設備らしく見せる。
            for (int handle = -1; handle <= 1; handle += 2) {
                const VECTOR baseCenter = VAdd(
                    VGet(obstacle.centerX, obstacle.height, obstacle.centerZ),
                    VScale(longDirection, handle * longHalf * 0.48f));
                const VECTOR left = VSub(baseCenter,
                                         VScale(longDirection, 0.42f));
                const VECTOR right = VAdd(baseCenter,
                                          VScale(longDirection, 0.42f));
                AddPipe(opaque, left, VAdd(left, VGet(0.0f, 0.34f, 0.0f)),
                        0.045f, darkPipe, false);
                AddPipe(opaque, right, VAdd(right, VGet(0.0f, 0.34f, 0.0f)),
                        0.045f, darkPipe, false);
                AddPipe(opaque, VAdd(left, VGet(0.0f, 0.34f, 0.0f)),
                        VAdd(right, VGet(0.0f, 0.34f, 0.0f)), 0.045f,
                        rustPipe, false);
            }
        }
    }

    // 遠景の火災と煙柱。壁の外で燃えている気配だけを出し、敵の視認性は保つ。
    constexpr float kFirePositions[5][2] = {
        {-72.0f, 58.0f}, {38.0f, 82.0f}, {84.0f, -34.0f},
        {-44.0f, -84.0f}, {8.0f, -96.0f},
    };
    for (int i = 0; i < 5; ++i) {
        const float flicker = 0.72f + 0.28f * std::sin(
            elapsedSeconds * (5.0f + i) + i * 1.7f) *
            std::sin(elapsedSeconds * 2.3f + i);
        const float x = kFirePositions[i][0];
        const float z = kFirePositions[i][1];
        AddFlatDisc(glow, x, 7.0f, z, 9.0f,
                    ScaleColor(MakeColor(255, 82, 28), 0.16f * flicker),
                    MakeColor(0, 0, 0), 24);
        AddLightBeam(glow, x, z, 1.0f, 24.0f, 3.2f, 5.5f,
                     ScaleColor(MakeColor(255, 96, 32), 0.10f * flicker));
        for (int puff = 0; puff < 6; ++puff) {
            const float cycle = std::fmod(
                puff / 6.0f + elapsedSeconds * 0.035f, 1.0f);
            AddFlatDisc(glow, x + cycle * 7.0f, 18.0f + cycle * 34.0f,
                        z + std::sin(cycle * 5.0f + i) * 3.0f,
                        5.0f + cycle * 11.0f,
                        ScaleColor(MakeColor(72, 58, 52),
                                   0.055f * std::sin(cycle * DX_PI_F)),
                        MakeColor(0, 0, 0), 20);
        }
    }
}

/// @brief 軸平行な箱とレイの交差距離を求める。
float RayBoxDistance(const VECTOR& origin, const VECTOR& direction,
                     const VECTOR& minimum, const VECTOR& maximum)
{
    float nearDistance = 0.0f;
    float farDistance = 1.0e9f;
    const float originValues[3] = {origin.x, origin.y, origin.z};
    const float directionValues[3] = {direction.x, direction.y, direction.z};
    const float minimumValues[3] = {minimum.x, minimum.y, minimum.z};
    const float maximumValues[3] = {maximum.x, maximum.y, maximum.z};

    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(directionValues[axis]) < 0.000001f) {
            if (originValues[axis] < minimumValues[axis] ||
                originValues[axis] > maximumValues[axis]) {
                return -1.0f;
            }
            continue;
        }
        float first = (minimumValues[axis] - originValues[axis]) /
                      directionValues[axis];
        float second = (maximumValues[axis] - originValues[axis]) /
                       directionValues[axis];
        if (first > second) {
            std::swap(first, second);
        }
        nearDistance = std::max(nearDistance, first);
        farDistance = std::min(farDistance, second);
        if (nearDistance > farDistance) {
            return -1.0f;
        }
    }
    return nearDistance;
}

/// @brief 頂点バッファを1回の描画呼び出しで出す。
void DrawGeometry(std::vector<VERTEX3D>& geometry)
{
    if (!geometry.empty()) {
        DrawPolygon3D(geometry.data(), static_cast<int>(geometry.size() / 3),
                      DX_NONE_GRAPH, FALSE);
    }
}

} // namespace

namespace Arena {

void SetTuningConfig(const TuningConfig* tuningConfig)
{
    g_tuningConfig = tuningConfig;
}

void Draw(float elapsedSeconds)
{
    // 毎フレームの確保を避けるため、用途別のジオメトリ用バッファを使い回す。
    static std::vector<VERTEX3D> skyGeometry;
    static std::vector<VERTEX3D> skyGlowGeometry;
    static std::vector<VERTEX3D> opaqueGeometry;
    static std::vector<VERTEX3D> glowGeometry;
    skyGeometry.clear();
    skyGlowGeometry.clear();
    opaqueGeometry.clear();
    glowGeometry.clear();
    if (skyGeometry.capacity() < 4096) {
        skyGeometry.reserve(4096);
    }
    if (skyGlowGeometry.capacity() < 4096) {
        skyGlowGeometry.reserve(4096);
    }
    if (opaqueGeometry.capacity() < 65536) {
        opaqueGeometry.reserve(65536);
    }
    if (glowGeometry.capacity() < 65536) {
        glowGeometry.reserve(65536);
    }

    const float pulse = 0.86f + 0.14f * std::sin(elapsedSeconds * 2.4f);
    const TuningValues defaults;
    const TuningValues& tuning =
        g_tuningConfig != nullptr ? g_tuningConfig->GetValues() : defaults;
    const ArenaTuning& arenaTuning = tuning.arena;
    const LightsTuning& lights = tuning.lights;
    const COLOR_U8 floorColor = TintColor(
        arenaTuning.floorColor, lights.ambientColor, lights.ambientIntensity);
    const COLOR_U8 wallColor = TintColor(
        arenaTuning.wallColor, lights.directionalColor,
        lights.directionalIntensity);
    const Palette palette = {
        ScaleColor(TintColor(arenaTuning.neonCyanColor, lights.neonColor, 1.0f),
                   pulse),
        ScaleColor(
            TintColor(arenaTuning.neonMagentaColor, lights.neonColor, 1.0f),
            pulse),
        MakeColor(255, 185, 70),
        floorColor,
        OffsetColor(floorColor, 10, 8, 6),
        OffsetColor(wallColor, 34, 28, 22),
        OffsetColor(wallColor, 4, 1, -2),
        wallColor,
        OffsetColor(wallColor, 14, 10, 7),
        MakeColor(34, 29, 27),
        MakeColor(30, 24, 22),
        MakeColor(20, 16, 15),
    };

    BuildSky(elapsedSeconds, palette, skyGeometry, skyGlowGeometry);
    BuildFloor(elapsedSeconds, palette, opaqueGeometry, glowGeometry);
    BuildBoundary(elapsedSeconds, palette, opaqueGeometry, glowGeometry);
    BuildObstacles(elapsedSeconds, palette, opaqueGeometry, glowGeometry);
    BuildSkyline(elapsedSeconds, palette, opaqueGeometry, glowGeometry);
    BuildAtmosphere(elapsedSeconds, palette, glowGeometry);
    BuildIndustrialDetails(elapsedSeconds, palette, opaqueGeometry,
                           glowGeometry);

    SetUseBackCulling(FALSE);

    // 空は霧の外側にあるため、霧を切って最初に描く。
    SetFogEnable(FALSE);
    DrawGeometry(skyGeometry);
    // 加算の光は深度へ書き込まない。後から描く敵やプレイヤーを切り抜かないため。
    SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
    SetWriteZBuffer3D(FALSE);
    DrawGeometry(skyGlowGeometry);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetWriteZBuffer3D(TRUE);

    // 霧は遠景だけを沈める範囲にし、アリーナ内の敵の視認性を落とさない。
    SetFogEnable(TRUE);
    SetFogColor(arenaTuning.fogColor.red, arenaTuning.fogColor.green,
                arenaTuning.fogColor.blue);
    SetFogStartEnd(arenaTuning.fogStart, arenaTuning.fogEnd);
    DrawGeometry(opaqueGeometry);

    SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
    SetWriteZBuffer3D(FALSE);
    DrawGeometry(glowGeometry);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetWriteZBuffer3D(TRUE);

    SetUseBackCulling(TRUE);
}

void ResolveCollision(VECTOR& position, float radius)
{
    const float limit = kHalfSize - radius;
    position.x = std::clamp(position.x, -limit, limit);
    position.z = std::clamp(position.z, -limit, limit);

    for (const Obstacle& obstacle : Obstacles()) {
        // 低い遮蔽物は跳び越えている間だけ通り抜けられる。
        if (position.y >= obstacle.height - 0.25f) {
            continue;
        }
        const float minimumX = obstacle.centerX - obstacle.halfWidth - radius;
        const float maximumX = obstacle.centerX + obstacle.halfWidth + radius;
        const float minimumZ = obstacle.centerZ - obstacle.halfDepth - radius;
        const float maximumZ = obstacle.centerZ + obstacle.halfDepth + radius;
        if (position.x <= minimumX || position.x >= maximumX ||
            position.z <= minimumZ || position.z >= maximumZ) {
            continue;
        }
        const float pushLeft = position.x - minimumX;
        const float pushRight = maximumX - position.x;
        const float pushBack = position.z - minimumZ;
        const float pushForward = maximumZ - position.z;
        const float minimumPush =
            std::min(std::min(pushLeft, pushRight), std::min(pushBack, pushForward));
        if (minimumPush == pushLeft) {
            position.x = minimumX;
        } else if (minimumPush == pushRight) {
            position.x = maximumX;
        } else if (minimumPush == pushBack) {
            position.z = minimumZ;
        } else {
            position.z = maximumZ;
        }
    }
}

float RaycastDistance(const VECTOR& origin, const VECTOR& direction,
                      float maxDistance)
{
    float bestDistance = -1.0f;
    const auto consider = [&bestDistance, maxDistance](float distance) {
        if (distance >= 0.0f && distance <= maxDistance &&
            (bestDistance < 0.0f || distance < bestDistance)) {
            bestDistance = distance;
        }
    };

    for (const Obstacle& obstacle : Obstacles()) {
        consider(RayBoxDistance(
            origin, direction,
            VGet(obstacle.centerX - obstacle.halfWidth, 0.0f,
                 obstacle.centerZ - obstacle.halfDepth),
            VGet(obstacle.centerX + obstacle.halfWidth, obstacle.height,
                 obstacle.centerZ + obstacle.halfDepth)));
    }

    const float wallOuter = kHalfSize + kWallThickness;
    consider(RayBoxDistance(origin, direction,
                            VGet(-wallOuter, 0.0f, kHalfSize),
                            VGet(wallOuter, kWallHeight, wallOuter)));
    consider(RayBoxDistance(origin, direction,
                            VGet(-wallOuter, 0.0f, -wallOuter),
                            VGet(wallOuter, kWallHeight, -kHalfSize)));
    consider(RayBoxDistance(origin, direction,
                            VGet(kHalfSize, 0.0f, -kHalfSize),
                            VGet(wallOuter, kWallHeight, kHalfSize)));
    consider(RayBoxDistance(origin, direction,
                            VGet(-wallOuter, 0.0f, -kHalfSize),
                            VGet(-kHalfSize, kWallHeight, kHalfSize)));
    return bestDistance;
}

bool IsPositionBlocked(float x, float z, float margin)
{
    for (const Obstacle& obstacle : Obstacles()) {
        if (std::abs(x - obstacle.centerX) <= obstacle.halfWidth + margin &&
            std::abs(z - obstacle.centerZ) <= obstacle.halfDepth + margin) {
            return true;
        }
    }
    return false;
}

void ResolveCameraCollision(VECTOR& cameraPosition, const VECTOR& targetPosition)
{
    const VECTOR toCamera = VSub(cameraPosition, targetPosition);
    const float distance = VSize(toCamera);
    if (distance < 0.001f) {
        return;
    }
    const VECTOR direction = VScale(toCamera, 1.0f / distance);
    const float hitDistance = RaycastDistance(targetPosition, direction, distance);
    if (hitDistance >= 0.0f) {
        // 壁の手前で止め、めり込みと画面の真っ暗化を避ける。
        const float safeDistance = std::max(1.2f, hitDistance - 0.45f);
        cameraPosition = VAdd(targetPosition, VScale(direction, safeDistance));
    }
    cameraPosition.y = std::max(cameraPosition.y, 0.8f);
}

} // namespace Arena
