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
#include "SceneLighting.h"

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

/// @brief 現在のステージ配置。既定は本編アリーナ。
Arena::StageLayout g_stageLayout = Arena::StageLayout::MainArena;

/// @brief チュートリアル専用練習場を使っているか。
bool IsTutorialYard()
{
    return g_stageLayout == Arena::StageLayout::TutorialYard;
}

/// @brief 練習場の境界壁までの半分の大きさ（m）。
/// @details 開始位置（南側）から的までの距離と、カメラが引く余地を
///          両方残せる範囲へ収める。設定の読み込み側でも同じ範囲へ
///          収めるため、実行中に値を変えても境界だけが跳ばない。
float TutorialHalfSize()
{
    const TuningValues defaults;
    const float halfSize =
        g_tuningConfig != nullptr
            ? g_tuningConfig->GetValues().arena.tutorialStageHalfSize
            : defaults.arena.tutorialStageHalfSize;
    return std::clamp(halfSize, 20.0f, 30.0f);
}

/// @brief 現在の境界壁までの半分の大きさ（m）。
float ActiveHalfSizeInternal()
{
    return IsTutorialYard() ? TutorialHalfSize() : Arena::kHalfSize;
}

/// @brief 練習場の隅と入口に立つ細い標識柱1つ分。
/// @details 主戦場には置かず、的の並ぶ中央レーンとカメラの動線を
///          空ける。見た目・体の衝突・射線・通行可否で同じ形を使う。
///          カメラ専用判定には入れないため、柱の角でカメラ距離が
///          跳ぶことはない。
struct TutorialPost {
    float centerX;
    float centerZ;
};

/// @brief 練習場の標識柱の位置。境界の大きさに追従する。
std::array<TutorialPost, 6> TutorialPosts()
{
    const float halfSize = TutorialHalfSize();
    const float corner = halfSize - 2.0f;
    return {{{-corner, -corner},
             {corner, -corner},
             {-corner, corner},
             {corner, corner},
             {-6.0f, -halfSize + 0.8f},
             {6.0f, -halfSize + 0.8f}}};
}

constexpr float kTutorialPostHalfSize = 0.45f;
constexpr float kTutorialPostHeight = 2.4f;

/// @brief 前フレームの不透明形状。シャドウマップ描画で再利用する。
/// @details 影パスは本描画より前に走るため、組み立て直さず前フレーム分を
///          使う。ステージは静的なので1フレーム遅れても見た目は変わらない。
std::vector<VERTEX3D> g_shadowCasterGeometry;

/// @brief 前フレームの空・発光・暗がり形状。反射描画で再利用する。
/// @details 反射パスは本描画より前に走るため、組み立て直さず
///          前フレーム分を使う。ネオンの明滅が1フレーム遅れるだけ
///          で、鏡像の位置は今フレームのカメラで決まる。
std::vector<VERTEX3D> g_skyGeometry;
std::vector<VERTEX3D> g_skyGlowGeometry;
std::vector<VERTEX3D> g_glowGeometry;
std::vector<VERTEX3D> g_arenaShadowGeometry;

/// @brief 設定から柱・遮蔽物一覧を作る。変更が無ければキャッシュを使う。
const std::vector<Obstacle>& Obstacles()
{
    // 練習場では本編の柱・遮蔽物を使わない。描画・衝突・射線・
    // カメラ判定・火花の発生源が同じ空の一覧を見るため、本編の
    // 障害物だけが見えない判定として残ることはない。
    static const std::vector<Obstacle> noObstacles;
    if (IsTutorialYard()) {
        return noObstacles;
    }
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


/// @brief 固定レベルレイアウトの台。見た目・地面高さ・衝突・射線で共有する。
struct Platform {
    float minimumX;
    float maximumX;
    float minimumZ;
    float maximumZ;
    float height;
    bool isSolid; ///< trueなら側面も塞ぐ。falseは下を通れるデッキ。
};

/// @brief 固定レベルレイアウトのスロープ。axis=0はZ方向、1はX方向へ高さが変わる。
struct Ramp {
    float minimumX;
    float maximumX;
    float minimumZ;
    float maximumZ;
    float heightAtMinimum;
    float heightAtMaximum;
    int axis;
};

/// @brief 固定構造物の軸平行判定。baseYからtopYまでを塞ぐ。
struct FixedObstacle {
    float minimumX;
    float maximumX;
    float minimumZ;
    float maximumZ;
    float baseY;
    float topY;
};

// 中央反応炉の基壇、東の整備通路、西の搬入ドック、北の炉前広場。
// 平らな四角に柱を置く構成ではなく、区画ごとに高さと役割を変える。
constexpr Platform kPlatforms[] = {
    {-9.0f, 9.0f, -8.0f, 12.0f, 1.2f, true},     // 中央基壇
    {20.0f, 31.0f, -18.0f, 18.0f, 2.4f, false}, // 東整備通路（下は判定で塞ぐ）
    {-31.0f, -21.0f, -2.0f, 20.0f, 1.6f, true}, // 西搬入ドック
    {-18.0f, 18.0f, 24.0f, 34.0f, 0.8f, true},  // 北炉前広場
    {-12.0f, 12.0f, -34.0f, -28.0f, 0.45f, true}, // 南搬入口の段
};

// スロープは入口まわりで敵とカメラが詰まらないよう、主戦場側の
// 開口を広く取る。地面高さ・描画・経路探索はこの表を共有する。
constexpr Ramp kRamps[] = {
    {-4.5f, 4.5f, -14.0f, -8.0f, 0.0f, 1.2f, 0},   // 基壇・南
    {-4.5f, 4.5f, 12.0f, 18.0f, 1.2f, 0.0f, 0},    // 基壇・北
    {-15.0f, -9.0f, -1.0f, 7.0f, 0.0f, 1.2f, 1},   // 基壇・西
    {9.0f, 15.0f, -5.0f, 3.0f, 1.2f, 0.0f, 1},     // 基壇・東
    {21.0f, 30.0f, -25.0f, -18.0f, 0.0f, 2.4f, 0}, // 東通路・南
    {21.0f, 30.0f, 18.0f, 25.0f, 2.4f, 0.0f, 0},   // 東通路・北
    {-30.0f, -22.0f, -9.0f, -2.0f, 0.0f, 1.6f, 0}, // 西ドック・南
    {-21.0f, -15.0f, 7.0f, 15.0f, 1.6f, 0.0f, 1},  // 西ドック・東
    {-6.0f, 6.0f, 18.0f, 24.0f, 0.0f, 0.8f, 0},    // 北炉前広場
    {-6.0f, 6.0f, -28.0f, -24.0f, 0.45f, 0.0f, 0}, // 南搬入口
};

/// @brief コンテナと設備1つ分の配置。判定・描画・材質で共有する。
/// @details 主戦場の中央と外周動線を空けるため、四つとも壁際へ寄せる。
///          判定だけ・見た目だけが古い位置に残らないよう、座標は
///          ここ1か所で決める。
struct ContainerSpec {
    float centerX;
    float centerZ;
    float halfWidth;
    float halfDepth;
    float height;
};

constexpr ContainerSpec kContainerSpecs[] = {
    {-29.5f, -20.0f, 2.5f, 1.75f, 2.6f}, // 南西コンテナ（西壁際）
    {24.0f, -31.5f, 2.5f, 1.75f, 2.6f},  // 南東コンテナ（南壁際）
    {-29.5f, 23.0f, 2.5f, 1.75f, 2.8f},  // 北西設備（西壁際）
    {23.0f, 31.5f, 2.5f, 1.75f, 2.8f},   // 北東設備（北壁際）
};

constexpr FixedObstacle kFixedObstacles[] = {
    {-3.0f, 3.0f, 0.0f, 6.0f, 1.2f, 8.2f},       // 反応炉コア
    {-8.2f, -6.2f, -2.0f, 8.0f, 1.2f, 3.4f},     // 基壇西フィン
    {6.2f, 8.2f, -2.0f, 8.0f, 1.2f, 3.4f},       // 基壇東フィン
    {-28.6f, -24.2f, 11.8f, 16.2f, 1.6f, 5.2f},   // 西ドックのタンク
    {-8.0f, -5.0f, 29.0f, 34.0f, 0.8f, 7.0f},     // 炉門・西柱
    {5.0f, 8.0f, 29.0f, 34.0f, 0.8f, 7.0f},       // 炉門・東柱
    // 配管橋の支柱は基壇東西スロープの上から外し、橋を長くして
    // 外周側へ寄せる。スロープの登り口を支柱で割らないためである。
    {-17.6f, -16.4f, 1.8f, 3.4f, 0.0f, 6.4f},     // 配管橋・西支柱
    {16.4f, 17.6f, 1.8f, 3.4f, 0.0f, 6.4f},       // 配管橋・東支柱
    {-17.6f, 17.6f, 1.8f, 3.4f, 5.8f, 6.5f},      // 配管橋の床
    {kContainerSpecs[0].centerX - kContainerSpecs[0].halfWidth,
     kContainerSpecs[0].centerX + kContainerSpecs[0].halfWidth,
     kContainerSpecs[0].centerZ - kContainerSpecs[0].halfDepth,
     kContainerSpecs[0].centerZ + kContainerSpecs[0].halfDepth, 0.0f,
     kContainerSpecs[0].height},
    {kContainerSpecs[1].centerX - kContainerSpecs[1].halfWidth,
     kContainerSpecs[1].centerX + kContainerSpecs[1].halfWidth,
     kContainerSpecs[1].centerZ - kContainerSpecs[1].halfDepth,
     kContainerSpecs[1].centerZ + kContainerSpecs[1].halfDepth, 0.0f,
     kContainerSpecs[1].height},
    {kContainerSpecs[2].centerX - kContainerSpecs[2].halfWidth,
     kContainerSpecs[2].centerX + kContainerSpecs[2].halfWidth,
     kContainerSpecs[2].centerZ - kContainerSpecs[2].halfDepth,
     kContainerSpecs[2].centerZ + kContainerSpecs[2].halfDepth, 0.0f,
     kContainerSpecs[2].height},
    {kContainerSpecs[3].centerX - kContainerSpecs[3].halfWidth,
     kContainerSpecs[3].centerX + kContainerSpecs[3].halfWidth,
     kContainerSpecs[3].centerZ - kContainerSpecs[3].halfDepth,
     kContainerSpecs[3].centerZ + kContainerSpecs[3].halfDepth, 0.0f,
     kContainerSpecs[3].height},
    // 壁際の小物も見た目と判定を合わせ、すり抜けを残さない。
    {-9.35f, -7.65f, -27.75f, -26.65f, 0.0f, 1.25f},  // 南搬入口・西キオスク
    {7.65f, 9.35f, -27.75f, -26.65f, 0.0f, 1.25f},    // 南搬入口・東キオスク
    {-7.0f, -5.4f, -33.2f, -31.6f, 0.45f, 5.6f},      // 南搬入口・西柱
    {5.4f, 7.0f, -33.2f, -31.6f, 0.45f, 5.6f},        // 南搬入口・東柱
    {-11.75f, -10.25f, 31.75f, 33.25f, 0.8f, 9.5f},   // 炉門・西排気管
    {10.25f, 11.75f, 31.75f, 33.25f, 0.8f, 9.5f},     // 炉門・東排気管
    // 東通路の網足場の側面。横からデッキ下へ潜り込めないよう、
    // 西・東の側面と、スロープ幅の外側になる南北の端に
    // 当たり判定だけを追加する（見た目のモデルは足さない）。
    // スロープ（x 21〜30）からの登り降りは塞がない。
    {19.85f, 20.15f, -18.0f, 18.0f, 0.0f, 2.12f},
    {30.85f, 31.15f, -18.0f, 18.0f, 0.0f, 2.12f},
    {20.0f, 21.0f, -18.15f, -17.85f, 0.0f, 2.12f},
    {30.0f, 31.0f, -18.15f, -17.85f, 0.0f, 2.12f},
    {20.0f, 21.0f, 17.85f, 18.15f, 0.0f, 2.12f},
    {30.0f, 31.0f, 17.85f, 18.15f, 0.0f, 2.12f},
    // 東通路の手すり。中央に飛び降り口を残す。
    {19.85f, 20.15f, -18.0f, -4.0f, 2.4f, 3.5f},
    {19.85f, 20.15f, 4.0f, 18.0f, 2.4f, 3.5f},
    {30.85f, 31.15f, -18.0f, 18.0f, 2.4f, 3.5f},
    // 西ドック東縁の手すり。スロープ部分は開ける。
    {-21.15f, -20.85f, -2.0f, 7.0f, 1.6f, 2.6f},
    {-21.15f, -20.85f, 15.0f, 20.0f, 1.6f, 2.6f},
};

bool IsInsideRect(float x, float z, float minimumX, float maximumX,
                  float minimumZ, float maximumZ)
{
    return x >= minimumX && x <= maximumX && z >= minimumZ && z <= maximumZ;
}

/// @brief 中央基壇は角を落とした形なので、地面判定でも角を落とす。
bool IsOnCentralDais(float x, float z)
{
    if (!IsInsideRect(x, z, -9.0f, 9.0f, -8.0f, 12.0f)) {
        return false;
    }
    const float cornerX = std::max(std::abs(x) - 7.0f, 0.0f);
    const float cornerZ = std::max(std::abs(z - 2.0f) - 8.0f, 0.0f);
    return cornerX + cornerZ <= 2.0f;
}

float RampHeight(const Ramp& ramp, float x, float z)
{
    const float rate = ramp.axis == 0
        ? (z - ramp.minimumZ) / (ramp.maximumZ - ramp.minimumZ)
        : (x - ramp.minimumX) / (ramp.maximumX - ramp.minimumX);
    return ramp.heightAtMinimum +
           (ramp.heightAtMaximum - ramp.heightAtMinimum) *
               std::clamp(rate, 0.0f, 1.0f);
}

bool IsInRamp(float x, float z, const Ramp& ramp)
{
    return IsInsideRect(x, z, ramp.minimumX, ramp.maximumX, ramp.minimumZ,
                        ramp.maximumZ);
}

/// @brief 台・スロープ・通路を含む地面高さ。描画と同じ固定レイアウトから求める。
float GroundHeightAt(float x, float z)
{
    if (IsTutorialYard()) {
        return 0.0f; // 練習場は全面が平坦で、段差とスロープが無い。
    }
    float ground = 0.0f;
    for (const Platform& platform : kPlatforms) {
        const bool isOn = (&platform == &kPlatforms[0])
                              ? IsOnCentralDais(x, z)
                              : IsInsideRect(x, z, platform.minimumX,
                                             platform.maximumX,
                                             platform.minimumZ,
                                             platform.maximumZ);
        if (isOn) {
            ground = std::max(ground, platform.height);
        }
    }
    for (const Ramp& ramp : kRamps) {
        if (IsInRamp(x, z, ramp)) {
            ground = std::max(ground, RampHeight(ramp, x, z));
        }
    }
    return ground;
}

/// @brief 現在の高さを基準にした足場高さ。
/// @details スロープと固体台は常に対象にする。下を通れるデッキだけは、
///          上面近くにいる場合に限るため、デッキ下の移動や着地で
///          上面へ吸い付かない。
float SupportHeightAt(float x, float z, float referenceY)
{
    if (IsTutorialYard()) {
        (void)referenceY;
        return 0.0f;
    }
    float ground = 0.0f;
    for (const Platform& platform : kPlatforms) {
        if (!platform.isSolid && referenceY < platform.height - 0.55f) {
            continue;
        }
        const bool isOn = (&platform == &kPlatforms[0])
                              ? IsOnCentralDais(x, z)
                              : IsInsideRect(x, z, platform.minimumX,
                                             platform.maximumX,
                                             platform.minimumZ,
                                             platform.maximumZ);
        if (isOn) {
            ground = std::max(ground, platform.height);
        }
    }
    for (const Ramp& ramp : kRamps) {
        if (IsInRamp(x, z, ramp)) {
            ground = std::max(ground, RampHeight(ramp, x, z));
        }
    }
    return ground;
}

/// @brief 軸平行の判定から円柱を水平方向へ押し出す。
void PushOutOfRect(VECTOR& position, float radius, float minimumX,
                   float maximumX, float minimumZ, float maximumZ)
{
    const float expandedMinimumX = minimumX - radius;
    const float expandedMaximumX = maximumX + radius;
    const float expandedMinimumZ = minimumZ - radius;
    const float expandedMaximumZ = maximumZ + radius;
    if (position.x <= expandedMinimumX || position.x >= expandedMaximumX ||
        position.z <= expandedMinimumZ || position.z >= expandedMaximumZ) {
        return;
    }
    const float pushLeft = position.x - expandedMinimumX;
    const float pushRight = expandedMaximumX - position.x;
    const float pushBack = position.z - expandedMinimumZ;
    const float pushForward = expandedMaximumZ - position.z;
    const float minimumPush =
        std::min(std::min(pushLeft, pushRight),
                 std::min(pushBack, pushForward));
    if (minimumPush == pushLeft) {
        position.x = expandedMinimumX;
    } else if (minimumPush == pushRight) {
        position.x = expandedMaximumX;
    } else if (minimumPush == pushBack) {
        position.z = expandedMinimumZ;
    } else {
        position.z = expandedMaximumZ;
    }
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

/// @brief 境界壁1辺分の座標系。tangentは壁沿い、inwardは内側向き。
struct WallSide {
    VECTOR origin;
    VECTOR tangent;
    VECTOR inward;
    COLOR_U8 accent;
};

/// @brief 壁面座標（壁沿い位置、内側への距離、高さ）をワールド座標へ変換する。
VECTOR WallPoint(const WallSide& side, float along, float inward, float y)
{
    return VAdd(side.origin,
                VAdd(VScale(side.tangent, along),
                     VAdd(VScale(side.inward, inward), VGet(0.0f, y, 0.0f))));
}

/// @brief 壁に沿った箱を追加する。
void AddWallBox(std::vector<VERTEX3D>& geometry, const WallSide& side,
                float alongMinimum, float alongMaximum, float inwardMinimum,
                float inwardMaximum, float minimumY, float maximumY,
                const COLOR_U8& color)
{
    VECTOR minimum = WallPoint(side, alongMinimum, inwardMinimum, minimumY);
    VECTOR maximum = minimum;
    for (float along : {alongMinimum, alongMaximum}) {
        for (float inward : {inwardMinimum, inwardMaximum}) {
            for (float y : {minimumY, maximumY}) {
                const VECTOR point = WallPoint(side, along, inward, y);
                minimum.x = std::min(minimum.x, point.x);
                minimum.y = std::min(minimum.y, point.y);
                minimum.z = std::min(minimum.z, point.z);
                maximum.x = std::max(maximum.x, point.x);
                maximum.y = std::max(maximum.y, point.y);
                maximum.z = std::max(maximum.z, point.z);
            }
        }
    }
    AddBox(geometry, minimum, maximum, color);
}

/// @brief レイと軸平行ボックスの交差距離。当たらなければ負の値。
float RayBoxDistance(const VECTOR& origin, const VECTOR& direction,
                     const VECTOR& minimum, const VECTOR& maximum)
{
    float nearDistance = 0.0f;
    float farDistance = 1.0e30f;
    const float origins[3] = {origin.x, origin.y, origin.z};
    const float directions[3] = {direction.x, direction.y, direction.z};
    const float minimums[3] = {minimum.x, minimum.y, minimum.z};
    const float maximums[3] = {maximum.x, maximum.y, maximum.z};
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(directions[axis]) < 1.0e-8f) {
            if (origins[axis] < minimums[axis] ||
                origins[axis] > maximums[axis]) {
                return -1.0f;
            }
            continue;
        }
        float first = (minimums[axis] - origins[axis]) / directions[axis];
        float second = (maximums[axis] - origins[axis]) / directions[axis];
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

/// @brief 境界壁と四隅の塔を組み立てる。衝突面は内側面のまま変えない。
/// @param halfSize 境界壁までの半分の大きさ。本編と練習場で共有する。
void BuildBoundary(float elapsedSeconds, const Palette& palette,
                   std::vector<VERTEX3D>& opaque, std::vector<VERTEX3D>& glow,
                   float halfSize)
{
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
        // 練習場でも同じ区画数になるよう、間隔は境界の大きさから決める。
        const float panelSpacing = halfSize * 0.25f;
        for (int panel = 0; panel < 8; ++panel) {
            const float centerAlong =
                -halfSize + (panel + 0.5f) * panelSpacing;
            const std::uint32_t seed =
                20000u + static_cast<std::uint32_t>(sideIndex * 40 + panel) * 7u;
            const COLOR_U8 panelColor =
                ScaleColor(palette.wallPanel, HashRange(seed, 0.85f, 1.12f));
            AddFaceQuad(opaque, WallPoint(side, centerAlong, 0.03f, 3.0f),
                        side.tangent, VGet(0.0f, 1.0f, 0.0f),
                        panelSpacing * 0.42f, 1.72f, panelColor);
            // パネル上端の細い発光と、斜め材の影。
            AddFaceQuad(glow, WallPoint(side, centerAlong, 0.05f, 4.78f),
                        side.tangent, VGet(0.0f, 1.0f, 0.0f),
                        panelSpacing * 0.42f, 0.035f,
                        ScaleColor(side.accent, 0.38f * pulse));
            const VECTOR braceFrom = WallPoint(
                side, centerAlong - panelSpacing * 0.39f, 0.05f, 1.45f);
            const VECTOR braceTo = WallPoint(
                side, centerAlong + panelSpacing * 0.39f, 0.05f, 2.85f);
            VECTOR braceWidth = VCross(VSub(braceTo, braceFrom), side.inward);
            braceWidth = VScale(braceWidth, 1.0f / VSize(braceWidth));
            AddSegmentQuad(opaque, braceFrom, braceTo, braceWidth, 0.09f,
                           ScaleColor(palette.metalDark, 1.25f),
                           ScaleColor(palette.metalDark, 1.25f));
        }

        // 付け柱。縦の発光ラインを通し、壁の区切りと距離感を作る。
        for (int pilaster = 0; pilaster < 7; ++pilaster) {
            const float along =
                -halfSize * 0.75f + pilaster * panelSpacing;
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

/// @brief スロープの斜面・踏み面・側桁・縁の発光を描く。
void AddRampVisual(const Ramp& ramp, const Palette& palette,
                   std::vector<VERTEX3D>& opaque,
                   std::vector<VERTEX3D>& glow)
{
    const float height00 = RampHeight(ramp, ramp.minimumX, ramp.minimumZ);
    const float height10 = RampHeight(ramp, ramp.maximumX, ramp.minimumZ);
    const float height11 = RampHeight(ramp, ramp.maximumX, ramp.maximumZ);
    const float height01 = RampHeight(ramp, ramp.minimumX, ramp.maximumZ);
    const VECTOR p00 = VGet(ramp.minimumX, height00, ramp.minimumZ);
    const VECTOR p10 = VGet(ramp.maximumX, height10, ramp.minimumZ);
    const VECTOR p11 = VGet(ramp.maximumX, height11, ramp.maximumZ);
    const VECTOR p01 = VGet(ramp.minimumX, height01, ramp.maximumZ);
    const COLOR_U8 deck = ScaleColor(palette.concrete, 0.92f);
    const COLOR_U8 deckBright = ScaleColor(palette.concrete, 1.12f);
    AddQuadGradient(opaque, p00, deck, p10, deck, p11, deckBright, p01,
                    deckBright, VGet(0.0f, 1.0f, 0.0f));
    // 側面は地面まで落とし、浮いた板に見せない。
    const COLOR_U8 side = ScaleColor(palette.metalDark, 1.25f);
    AddQuad(opaque, VGet(p00.x, 0.0f, p00.z), p00, p01,
            VGet(p01.x, 0.0f, p01.z), VGet(-1.0f, 0.0f, 0.0f), side);
    AddQuad(opaque, p10, VGet(p10.x, 0.0f, p10.z),
            VGet(p11.x, 0.0f, p11.z), p11, VGet(1.0f, 0.0f, 0.0f), side);
    AddQuad(opaque, VGet(p00.x, 0.0f, p00.z),
            VGet(p10.x, 0.0f, p10.z), p10, p00, VGet(0.0f, 0.0f, -1.0f),
            ScaleColor(side, 0.85f));
    AddQuad(opaque, p01, p11, VGet(p11.x, 0.0f, p11.z),
            VGet(p01.x, 0.0f, p01.z), VGet(0.0f, 0.0f, 1.0f),
            ScaleColor(side, 1.05f));
    // 踏み面の滑り止めと、両縁の非常灯ライン。
    constexpr int kTreads = 9;
    for (int i = 1; i < kTreads; ++i) {
        const float rate = static_cast<float>(i) / kTreads;
        const VECTOR left = VAdd(VScale(p00, 1.0f - rate), VScale(p01, rate));
        const VECTOR right = VAdd(VScale(p10, 1.0f - rate), VScale(p11, rate));
        const COLOR_U8 tread = (i % 2 == 0)
                                   ? ScaleColor(palette.gold, 0.38f)
                                   : ScaleColor(palette.metalDark, 1.7f);
        AddFlatSegment(opaque, VAdd(left, VGet(0.0f, 0.025f, 0.0f)),
                       VAdd(right, VGet(0.0f, 0.025f, 0.0f)), 0.07f, tread,
                       tread);
    }
    const COLOR_U8 edge = ScaleColor(palette.magenta, 0.72f);
    AddFlatSegment(glow, VAdd(p00, VGet(0.0f, 0.04f, 0.0f)),
                   VAdd(p01, VGet(0.0f, 0.04f, 0.0f)), 0.055f, edge, edge);
    AddFlatSegment(glow, VAdd(p10, VGet(0.0f, 0.04f, 0.0f)),
                   VAdd(p11, VGet(0.0f, 0.04f, 0.0f)), 0.055f, edge, edge);
}

/// @brief 手すりの支柱と二段の横桟を描く。判定は固定構造物側と合わせる。
void AddRailing(float fromX, float fromZ, float toX, float toZ, float baseY,
                const Palette& palette, std::vector<VERTEX3D>& opaque,
                std::vector<VERTEX3D>& glow)
{
    const VECTOR from = VGet(fromX, baseY, fromZ);
    const VECTOR to = VGet(toX, baseY, toZ);
    const float length = VSize(VSub(to, from));
    const int posts = std::max(2, static_cast<int>(length / 1.8f));
    for (int i = 0; i <= posts; ++i) {
        const float rate = static_cast<float>(i) / posts;
        const VECTOR point = VAdd(VScale(from, 1.0f - rate), VScale(to, rate));
        AddPipe(opaque, point, VAdd(point, VGet(0.0f, 1.05f, 0.0f)), 0.045f,
                ScaleColor(palette.metalDark, 1.8f), false);
    }
    for (float height : {0.55f, 1.05f}) {
        AddPipe(opaque, VAdd(from, VGet(0.0f, height, 0.0f)),
                VAdd(to, VGet(0.0f, height, 0.0f)), 0.04f,
                ScaleColor(palette.metalDark, 2.0f), false);
    }
    const COLOR_U8 light = ScaleColor(palette.magenta, 0.65f);
    AddFlatSegment(glow, VAdd(from, VGet(0.0f, 1.12f, 0.0f)),
                   VAdd(to, VGet(0.0f, 1.12f, 0.0f)), 0.035f, light, light);
}

/// @brief チュートリアル専用の練習場を組み立てる。
/// @details 本編と同じ空・境界壁・材質・非常灯の色を使いながら、
///          中央基壇・スロープ・配管橋・柱・遮蔽物を持たない平坦な
///          広場にする。開始位置から北へ伸びる中央レーンと、的を
///          置く位置の輪だけを床に描き、1操作ずつの練習で見る場所を
///          迷わせない。標識柱は隅と南入口だけに置き、カメラが
///          引っ掛かる形を主戦場へ持ち込まない。
void BuildTutorialYard(float elapsedSeconds, const Palette& palette,
                       std::vector<VERTEX3D>& opaque,
                       std::vector<VERTEX3D>& glow)
{
    const float halfSize = TutorialHalfSize();
    const float pulse = 0.84f + 0.16f * std::sin(elapsedSeconds * 2.2f);

    // 練習場の外側は本編と同じ敷地の地面で埋め、壁の外が虚空に
    // 見えないようにする。境界壁より外へは出られない。
    AddFlatQuad(opaque, 0.0f, 0.0f, Arena::kHalfSize, Arena::kHalfSize,
                -0.08f, MakeColor(20, 16, 14));
    AddFlatQuad(opaque, 0.0f, 0.0f, halfSize, halfSize, -0.04f,
                MakeColor(16, 13, 12));

    // 床パネル。中央レーンだけ少し明るくし、進む方向が分かるようにする。
    constexpr int kPanelCount = 12;
    const float panelSize = halfSize * 2.0f / kPanelCount;
    for (int panelZ = 0; panelZ < kPanelCount; ++panelZ) {
        for (int panelX = 0; panelX < kPanelCount; ++panelX) {
            const float centerX =
                -halfSize + (panelX + 0.5f) * panelSize;
            const float centerZ =
                -halfSize + (panelZ + 0.5f) * panelSize;
            const bool isLane = std::abs(centerX) < 6.0f;
            const std::uint32_t seed =
                41000u + static_cast<std::uint32_t>(panelZ * kPanelCount +
                                                   panelX) *
                             13u;
            COLOR_U8 color = ScaleColor(
                isLane ? palette.floorLight : palette.floorDark,
                HashRange(seed, 0.92f, 1.08f));
            if ((panelX + panelZ) % 2 == 0) {
                color = OffsetColor(color, 5, 4, 3);
            }
            AddFlatQuad(opaque, centerX, centerZ, panelSize * 0.495f,
                        panelSize * 0.495f, 0.0f, color);
        }
    }

    // 中央レーンの両縁。左は端末光、右は非常灯で、本編の色分けと揃える。
    const COLOR_U8 laneLeft = ScaleColor(palette.cyan, 0.72f * pulse);
    const COLOR_U8 laneRight = ScaleColor(palette.magenta, 0.72f * pulse);
    AddFlatSegment(glow, VGet(-6.0f, 0.03f, -halfSize + 0.4f),
                   VGet(-6.0f, 0.03f, halfSize - 0.4f), 0.07f, laneLeft,
                   laneLeft);
    AddFlatSegment(glow, VGet(6.0f, 0.03f, -halfSize + 0.4f),
                   VGet(6.0f, 0.03f, halfSize - 0.4f), 0.07f, laneRight,
                   laneRight);
    // 距離の目盛り。開始位置から的までの距離感を床で読めるようにする。
    for (float z = -halfSize + 4.0f; z < halfSize - 1.0f; z += 4.0f) {
        const COLOR_U8 tick = ScaleColor(palette.gold, 0.42f);
        AddFlatSegment(opaque, VGet(-6.45f, 0.025f, z),
                       VGet(-6.05f, 0.025f, z), 0.05f, tick, tick);
        AddFlatSegment(opaque, VGet(6.05f, 0.025f, z),
                       VGet(6.45f, 0.025f, z), 0.05f, tick, tick);
    }

    // 開始位置と的の輪。開始位置はプレイヤーの初期位置（南側）、
    // 金の輪は通常の的、北の輪は遠くの的を置く目安である。
    AddFlatRing(glow, 0.0f, 0.035f, -16.0f, 1.45f, 1.62f,
                ScaleColor(palette.cyan, 0.78f * pulse),
                ScaleColor(palette.cyan, 0.30f), 48, 3,
                elapsedSeconds * 0.10f);
    AddFlatRing(glow, 0.0f, 0.035f, -2.0f, 2.75f, 2.95f,
                ScaleColor(palette.gold, 0.82f * pulse),
                ScaleColor(palette.gold, 0.34f), 64, 4,
                -elapsedSeconds * 0.08f);
    AddFlatRing(glow, 0.0f, 0.035f, -2.0f, 1.15f, 1.28f,
                ScaleColor(palette.gold, 0.48f),
                ScaleColor(palette.gold, 0.20f), 48);
    if (halfSize >= 22.0f) {
        AddFlatRing(glow, 0.0f, 0.035f, 10.0f, 2.15f, 2.32f,
                    ScaleColor(palette.cyan, 0.62f * pulse),
                    ScaleColor(palette.cyan, 0.26f), 56, 4,
                    elapsedSeconds * 0.09f);
    }

    // 隅と南入口の標識柱。判定は TutorialPosts と同じ位置・太さで、
    // 見た目だけの柱やすり抜けられる柱を残さない。
    const std::array<TutorialPost, 6> posts = TutorialPosts();
    for (std::size_t i = 0; i < posts.size(); ++i) {
        const TutorialPost& post = posts[i];
        const COLOR_U8 accent = (i % 2 == 0) ? palette.cyan : palette.magenta;
        AddChamferedPrism(opaque, post.centerX, post.centerZ,
                          kTutorialPostHalfSize + 0.16f,
                          kTutorialPostHalfSize + 0.16f, 0.0f, 0.24f, 0.24f,
                          palette.metalDark);
        AddChamferedPrism(opaque, post.centerX, post.centerZ,
                          kTutorialPostHalfSize, kTutorialPostHalfSize, 0.24f,
                          kTutorialPostHeight - 0.28f, 0.18f,
                          palette.concreteDark);
        AddChamferedPrism(opaque, post.centerX, post.centerZ,
                          kTutorialPostHalfSize + 0.08f,
                          kTutorialPostHalfSize + 0.08f,
                          kTutorialPostHeight - 0.28f, kTutorialPostHeight,
                          0.2f, palette.metalDark);
        AddFlatQuad(glow, post.centerX, post.centerZ,
                    kTutorialPostHalfSize * 0.72f,
                    kTutorialPostHalfSize * 0.72f, kTutorialPostHeight + 0.02f,
                    ScaleColor(accent, 0.88f * pulse));
        AddLightBeam(glow, post.centerX, post.centerZ, kTutorialPostHeight,
                     kTutorialPostHeight + 4.2f, 0.30f, 0.12f,
                     ScaleColor(accent, 0.20f * pulse));
        AddFlatDisc(glow, post.centerX, 0.02f, post.centerZ, 1.45f,
                    ScaleColor(accent, 0.13f * pulse), MakeColor(0, 0, 0),
                    24);
    }

    // 北壁の的の背景。遠くの的が壁と重なっても輪郭を拾えるよう、
    // 壁面へ薄い発光の枠だけを置く（判定は境界壁そのもの）。
    const float backZ = halfSize - 0.06f;
    const COLOR_U8 frame = ScaleColor(palette.gold, 0.50f * pulse);
    AddFaceQuad(glow, VGet(0.0f, 5.25f, backZ), VGet(1.0f, 0.0f, 0.0f),
                VGet(0.0f, 1.0f, 0.0f), 6.0f, 0.06f, frame);
    AddFaceQuad(glow, VGet(-6.0f, 2.7f, backZ), VGet(1.0f, 0.0f, 0.0f),
                VGet(0.0f, 1.0f, 0.0f), 0.06f, 2.55f,
                ScaleColor(palette.cyan, 0.46f * pulse));
    AddFaceQuad(glow, VGet(6.0f, 2.7f, backZ), VGet(1.0f, 0.0f, 0.0f),
                VGet(0.0f, 1.0f, 0.0f), 0.06f, 2.55f,
                ScaleColor(palette.magenta, 0.46f * pulse));
}

/// @brief 区画ごとに役割の違う立体レベルを組み立てる。
/// @details 中央基壇と反応炉、東の整備通路、西の搬入ドック、北の炉門、
///          南の搬入口、配管橋を固定レイアウトとして描く。地面高さ・衝突・
///          射線・NavMeshは同じ kPlatforms / kRamps / kFixedObstacles を使う。
void BuildLevel(float elapsedSeconds, const Palette& palette,
                std::vector<VERTEX3D>& opaque,
                std::vector<VERTEX3D>& glow)
{
    const float pulse = 0.82f + 0.18f * std::sin(elapsedSeconds * 2.2f);
    const float flicker =
        (std::sin(elapsedSeconds * 17.0f) > 0.92f) ? 0.35f : 1.0f;

    // ---- 地面: 区画ごとに材質と色温度を変える ----
    AddFlatQuad(opaque, 0.0f, 0.0f, Arena::kHalfSize, Arena::kHalfSize, -0.05f,
                MakeColor(14, 11, 10));
    constexpr int kPanelCount = 16;
    constexpr float kPanelSize = 4.25f;
    for (int panelZ = 0; panelZ < kPanelCount; ++panelZ) {
        for (int panelX = 0; panelX < kPanelCount; ++panelX) {
            const float centerX =
                -Arena::kHalfSize + (panelX + 0.5f) * kPanelSize;
            const float centerZ =
                -Arena::kHalfSize + (panelZ + 0.5f) * kPanelSize;
            bool isCoveredByPlatform = false;
            for (const Platform& platform : kPlatforms) {
                if (platform.isSolid &&
                    IsInsideRect(centerX, centerZ, platform.minimumX,
                                 platform.maximumX, platform.minimumZ,
                                 platform.maximumZ)) {
                    isCoveredByPlatform = true;
                }
            }
            for (const Ramp& ramp : kRamps) {
                if (IsInRamp(centerX, centerZ, ramp)) {
                    isCoveredByPlatform = true;
                }
            }
            if (isCoveredByPlatform) {
                continue; // 台の下は台側で描く。通路の下の床は描く。
            }
            const std::uint32_t seed = 7000u +
                static_cast<std::uint32_t>(panelZ * kPanelCount + panelX) * 17u;
            COLOR_U8 base = ((panelX + panelZ) % 2 == 0) ? palette.floorDark
                                                          : palette.floorLight;
            if (centerX < -10.0f) {
                base = MixColor(base, MakeColor(34, 42, 40), 0.45f); // 西: 湿った緑灰
            } else if (centerX > 10.0f) {
                base = MixColor(base, MakeColor(58, 40, 30), 0.40f); // 東: 錆色
            }
            if (centerZ > 18.0f) {
                base = MixColor(base, MakeColor(62, 32, 24), 0.35f); // 北: 炉の熱
            }
            const COLOR_U8 color =
                ScaleColor(base, HashRange(seed, 0.86f, 1.12f));
            const float halfPanel = kPanelSize * 0.5f;
            const float inset = (panelX % 4 == 0 || panelZ % 4 == 0) ? 0.09f
                                                                      : 0.04f;
            AddQuadGradient(
                opaque,
                VGet(centerX - halfPanel + inset, 0.0f,
                     centerZ - halfPanel + inset),
                ScaleColor(color, 0.92f),
                VGet(centerX + halfPanel - inset, 0.0f,
                     centerZ - halfPanel + inset),
                color,
                VGet(centerX + halfPanel - inset, 0.0f,
                     centerZ + halfPanel - inset),
                ScaleColor(color, 1.08f),
                VGet(centerX - halfPanel + inset, 0.0f,
                     centerZ + halfPanel - inset),
                color, VGet(0.0f, 1.0f, 0.0f));
        }
    }
    // 西の排水格子帯。桟を並べて、ただの色分けにしない。
    for (float z = -23.0f; z <= 23.0f; z += 0.55f) {
        AddFlatQuad(opaque, -15.0f, z, 2.6f, 0.13f, 0.015f,
                    ScaleColor(palette.metalDark, 1.35f));
    }
    AddFlatQuad(opaque, -15.0f, 0.0f, 2.85f, 23.5f, 0.004f,
                MakeColor(10, 12, 11));
    for (float z = -23.0f; z <= 23.0f; z += 0.55f) {
        AddFlatQuad(opaque, -15.0f, z, 2.6f, 0.13f, 0.02f,
                    ScaleColor(palette.metalDark, 1.5f));
    }
    // 南搬入口から基壇へ続く誘導レーンと危険表示。
    for (float z = -27.0f; z <= -9.0f; z += 1.4f) {
        const COLOR_U8 stripe = (static_cast<int>((z + 27.0f) / 1.4f) % 2 == 0)
                                    ? ScaleColor(palette.gold, 0.34f)
                                    : ScaleColor(palette.metalDark, 1.2f);
        AddFlatQuad(opaque, -5.4f, z, 0.28f, 0.62f, 0.018f, stripe);
        AddFlatQuad(opaque, 5.4f, z, 0.28f, 0.62f, 0.018f, stripe);
    }
    // 基壇北スロープから炉前広場へ続く誘導レーン。広げた入口の
    // 幅を床の表示でも読み取れるようにし、空けた動線の質感を保つ。
    for (float z = 18.6f; z <= 23.4f; z += 1.4f) {
        const COLOR_U8 stripe =
            (static_cast<int>((z - 18.6f) / 1.4f) % 2 == 0)
                ? ScaleColor(palette.gold, 0.30f)
                : ScaleColor(palette.metalDark, 1.2f);
        AddFlatQuad(opaque, -6.9f, z, 0.28f, 0.62f, 0.018f, stripe);
        AddFlatQuad(opaque, 6.9f, z, 0.28f, 0.62f, 0.018f, stripe);
    }
    // 汚れ・油だまり・擦れ跡。
    for (int i = 0; i < 46; ++i) {
        const std::uint32_t seed = 11000u + static_cast<std::uint32_t>(i) * 31u;
        const float x = HashRange(seed, -32.0f, 32.0f);
        const float z = HashRange(seed + 1u, -32.0f, 32.0f);
        if (GroundHeightAt(x, z) > 0.05f) {
            continue;
        }
        AddRotatedFlatQuad(opaque, x, z, HashRange(seed + 2u, 0.7f, 2.3f),
                           HashRange(seed + 3u, 0.25f, 0.7f),
                           Hash01(seed + 4u) * DX_PI_F, 0.008f,
                           ScaleColor(MakeColor(24, 18, 15),
                                      HashRange(seed + 5u, 0.9f, 1.15f)));
        if (i % 3 == 0) {
            AddFlatDisc(glow, x, 0.012f, z, HashRange(seed + 6u, 0.8f, 1.7f),
                        ScaleColor(palette.cyan, 0.05f), MakeColor(0, 0, 0),
                        20);
        }
    }

    // ---- スロープ ----
    for (const Ramp& ramp : kRamps) {
        AddRampVisual(ramp, palette, opaque, glow);
    }

    // ---- 中央基壇と反応炉 ----
    AddChamferedPrism(opaque, 0.0f, 2.0f, 9.0f, 10.0f, 0.0f, 1.12f, 2.0f,
                      palette.concreteDark);
    AddChamferedPrism(opaque, 0.0f, 2.0f, 8.35f, 9.35f, 1.12f, 1.2f, 1.8f,
                      palette.concrete);
    // 基壇上面の継ぎ目と発光する方位線。コイン反射の距離感の目盛りになる。
    for (float offset : {-6.0f, -3.0f, 3.0f, 6.0f}) {
        AddFlatSegment(opaque, VGet(offset, 1.215f, -6.5f),
                       VGet(offset, 1.215f, 10.5f), 0.035f,
                       ScaleColor(palette.metalDark, 1.4f),
                       ScaleColor(palette.metalDark, 1.4f));
    }
    const COLOR_U8 daisEdge = ScaleColor(palette.magenta, 0.8f * pulse);
    AddFlatSegment(glow, VGet(-7.0f, 1.24f, -7.6f), VGet(7.0f, 1.24f, -7.6f),
                   0.06f, daisEdge, daisEdge);
    AddFlatSegment(glow, VGet(-7.0f, 1.24f, 11.6f), VGet(7.0f, 1.24f, 11.6f),
                   0.06f, daisEdge, daisEdge);
    AddHazardStripes(opaque, VGet(-8.6f, 0.0f, -8.05f), VGet(1.0f, 0.0f, 0.0f),
                     17.2f, 0.08f, 0.34f, ScaleColor(palette.gold, 0.55f),
                     ScaleColor(palette.metalDark, 0.9f));
    for (float x : {-6.0f, 0.0f, 6.0f}) {
        AddGrateFace(opaque, VGet(x, 0.62f, -8.04f), VGet(1.0f, 0.0f, 0.0f),
                     VGet(0.0f, 0.0f, -1.0f), 1.5f, 0.42f, palette);
    }
    // 反応炉コア。段付きの八角塔、縦の発光スリット、回る光の輪。
    AddChamferedPrism(opaque, 0.0f, 3.0f, 3.0f, 3.0f, 1.2f, 5.4f, 1.1f,
                      palette.concrete);
    AddChamferedPrism(opaque, 0.0f, 3.0f, 2.35f, 2.35f, 5.4f, 7.4f, 0.9f,
                      palette.concreteDark);
    AddChamferedPrism(opaque, 0.0f, 3.0f, 1.45f, 1.45f, 7.4f, 8.2f, 0.6f,
                      palette.metalDark);
    for (int i = 0; i < 8; ++i) {
        const float angle = DX_PI_F * 2.0f * i / 8.0f + DX_PI_F * 0.125f;
        const VECTOR normal = VGet(std::cos(angle), 0.0f, std::sin(angle));
        const VECTOR center = VAdd(VGet(0.0f, 3.6f, 3.0f),
                                   VScale(normal, 2.78f));
        AddFaceQuad(glow, center, VGet(-normal.z, 0.0f, normal.x),
                    VGet(0.0f, 1.0f, 0.0f), 0.14f, 1.9f,
                    ScaleColor(palette.magenta, 0.95f * pulse));
        AddFaceQuad(opaque, VAdd(center, VGet(0.0f, -2.15f, 0.0f)),
                    VGet(-normal.z, 0.0f, normal.x), VGet(0.0f, 1.0f, 0.0f),
                    0.55f, 0.28f, ScaleColor(palette.metalDark, 1.5f));
    }
    for (float ringY : {2.0f, 5.45f, 7.45f}) {
        AddFlatRing(glow, 0.0f, ringY, 3.0f, 3.55f, 3.85f,
                    ScaleColor(palette.gold, 0.65f * pulse),
                    ScaleColor(palette.magenta, 0.35f * pulse), 40, 5,
                    elapsedSeconds * 0.25f);
    }
    AddLightBeam(glow, 0.0f, 3.0f, 8.2f, 26.0f, 1.1f, 0.25f,
                 ScaleColor(palette.magenta, 0.30f * pulse));
    // 基壇両脇の放熱フィン。薄板を並べ、遮蔽としても働く。
    for (float side : {-1.0f, 1.0f}) {
        for (int i = 0; i < 7; ++i) {
            const float z = -1.2f + i * 1.45f;
            AddBox(opaque, VGet(side * 7.2f - 0.85f, 1.2f, z - 0.16f),
                   VGet(side * 7.2f + 0.85f, 3.4f, z + 0.16f),
                   ScaleColor(palette.metalDark, 1.35f));
            AddFaceQuad(glow, VGet(side * 7.2f, 2.9f, z + 0.18f),
                        VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f), 0.72f,
                        0.05f, ScaleColor(palette.magenta, 0.55f * pulse));
        }
        AddPipe(opaque, VGet(side * 3.0f, 2.0f, 3.0f),
                VGet(side * 7.2f, 1.55f, 3.0f), 0.28f,
                ScaleColor(palette.metalDark, 1.45f));
        AddCable(opaque, VGet(side * 2.2f, 7.2f, 3.0f),
                 VGet(side * 8.4f, 2.6f, -5.5f), 1.1f, 0.045f,
                 MakeColor(18, 15, 13));
    }

    // ---- 東の整備通路 ----
    AddBox(opaque, VGet(20.0f, 2.12f, -18.0f), VGet(31.0f, 2.4f, 18.0f),
           palette.concreteDark);
    for (float z = -17.4f; z <= 17.4f; z += 1.2f) {
        AddFlatQuad(opaque, 25.5f, z, 5.35f, 0.34f, 2.415f,
                    ScaleColor(palette.metalDark, 1.55f));
    }
    for (float z : {-16.0f, -8.0f, 0.0f, 8.0f, 16.0f}) {
        for (float x : {21.0f, 30.0f}) {
            AddChamferedPrism(opaque, x, z, 0.55f, 0.55f, 0.0f, 2.12f, 0.22f,
                              palette.concrete);
        }
        // 斜めのトラスで、下を通れる高さと構造の読み取りを作る。
        AddSegmentQuad(opaque, VGet(21.0f, 0.25f, z), VGet(30.0f, 2.05f, z),
                       VGet(0.0f, 0.0f, 1.0f), 0.11f,
                       ScaleColor(palette.metalDark, 1.7f),
                       ScaleColor(palette.metalDark, 1.7f));
        AddSegmentQuad(opaque, VGet(21.0f, 2.05f, z), VGet(30.0f, 0.25f, z),
                       VGet(0.0f, 0.0f, 1.0f), 0.11f,
                       ScaleColor(palette.metalDark, 1.45f),
                       ScaleColor(palette.metalDark, 1.45f));
        AddFaceQuad(glow, VGet(25.5f, 1.95f, z - 0.06f),
                    VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f), 4.6f,
                    0.05f, ScaleColor(palette.cyan, 0.5f * pulse));
    }
    AddRailing(20.0f, -18.0f, 20.0f, -4.0f, 2.4f, palette, opaque, glow);
    AddRailing(20.0f, 4.0f, 20.0f, 18.0f, 2.4f, palette, opaque, glow);
    AddRailing(31.0f, -18.0f, 31.0f, 18.0f, 2.4f, palette, opaque, glow);
    AddWarningSign(opaque, glow, VGet(20.0f, 3.0f, 0.0f),
                   VGet(0.0f, 0.0f, 1.0f), VGet(-1.0f, 0.0f, 0.0f), 1.0f,
                   flicker, palette);

    // ---- 西の搬入ドック ----
    AddChamferedPrism(opaque, -26.0f, 9.0f, 5.0f, 11.0f, 0.0f, 1.52f, 1.0f,
                      palette.concreteDark);
    AddChamferedPrism(opaque, -26.0f, 9.0f, 4.45f, 10.45f, 1.52f, 1.6f, 0.8f,
                      palette.concrete);
    // シャッター門。横桟の重なりで巻き上げ扉らしくする。
    for (int i = 0; i < 9; ++i) {
        const float y = 1.9f + i * 0.52f;
        AddFaceQuad(opaque, VGet(-30.92f, y, 9.0f), VGet(0.0f, 0.0f, 1.0f),
                    VGet(0.0f, 1.0f, 0.0f), 4.2f, 0.22f,
                    ScaleColor(palette.metalDark, 1.25f + 0.08f * (i % 2)));
    }
    AddFaceQuad(glow, VGet(-30.88f, 6.75f, 9.0f), VGet(0.0f, 0.0f, 1.0f),
                VGet(0.0f, 1.0f, 0.0f), 4.2f, 0.07f,
                ScaleColor(palette.cyan, 0.8f * pulse));
    // タンクと配管・バルブ。
    AddPipe(opaque, VGet(-26.4f, 1.6f, 14.0f), VGet(-26.4f, 5.2f, 14.0f),
            2.05f, ScaleColor(palette.concrete, 0.95f), false);
    for (float y : {2.4f, 3.6f, 4.8f}) {
        AddFlatRing(opaque, -26.4f, y, 14.0f, 2.02f, 2.18f,
                    ScaleColor(palette.metalDark, 1.6f),
                    ScaleColor(palette.metalDark, 1.6f), 28);
    }
    AddPipe(opaque, VGet(-26.4f, 4.6f, 14.0f), VGet(-21.5f, 2.2f, 14.0f),
            0.24f, ScaleColor(palette.metalDark, 1.5f));
    AddValveWheel(opaque, VGet(-23.6f, 3.1f, 14.0f), VGet(0.0f, 0.0f, 1.0f),
                  VGet(1.0f, 0.0f, 0.0f), 0.55f,
                  ScaleColor(palette.magenta, 0.75f));
    AddRailing(-21.0f, -2.0f, -21.0f, 7.0f, 1.6f, palette, opaque, glow);
    AddRailing(-21.0f, 15.0f, -21.0f, 20.0f, 1.6f, palette, opaque, glow);
    AddSteamVent(glow, VGet(-29.5f, 1.7f, 2.0f), elapsedSeconds, 4100u, 1.0f);

    // ---- 北の炉前広場と炉門 ----
    AddChamferedPrism(opaque, 0.0f, 29.0f, 18.0f, 5.0f, 0.0f, 0.8f, 1.4f,
                      palette.concreteDark);
    for (float side : {-1.0f, 1.0f}) {
        AddChamferedPrism(opaque, side * 6.5f, 31.5f, 1.5f, 2.5f, 0.8f, 7.0f,
                          0.55f, palette.concrete);
        AddFaceQuad(glow, VGet(side * 5.0f, 4.0f, 31.5f),
                    VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 1.0f, 0.0f), 1.9f,
                    0.09f, ScaleColor(palette.magenta, 0.9f * pulse));
        AddWarningSign(opaque, glow, VGet(side * 6.5f, 5.7f, 28.96f),
                       VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 0.0f, -1.0f), 1.15f,
                       flicker, palette);
        AddPipe(opaque, VGet(side * 11.0f, 0.8f, 32.5f),
                VGet(side * 11.0f, 9.5f, 32.5f), 0.75f,
                ScaleColor(palette.metalDark, 1.35f), false);
        AddSteamVent(glow, VGet(side * 11.0f, 9.6f, 32.5f), elapsedSeconds,
                     side < 0.0f ? 5200u : 5300u, 1.35f);
    }
    // 炉門の楣と、奥で明滅する炉口。
    AddBox(opaque, VGet(-8.0f, 6.2f, 29.4f), VGet(8.0f, 7.3f, 33.6f),
           palette.concreteDark);
    AddFaceQuad(opaque, VGet(0.0f, 3.4f, 33.55f), VGet(1.0f, 0.0f, 0.0f),
                VGet(0.0f, 1.0f, 0.0f), 4.8f, 2.6f, MakeColor(12, 7, 5));
    const float furnacePulse =
        0.72f + 0.28f * std::sin(elapsedSeconds * 3.1f);
    AddFaceQuad(glow, VGet(0.0f, 2.5f, 33.48f), VGet(1.0f, 0.0f, 0.0f),
                VGet(0.0f, 1.0f, 0.0f), 4.1f, 1.55f,
                ScaleColor(MakeColor(255, 82, 24), 0.55f * furnacePulse));
    for (int i = 0; i < 7; ++i) {
        const float x = -3.6f + i * 1.2f;
        AddFaceQuad(glow, VGet(x, 2.2f + 0.35f * std::sin(elapsedSeconds * 4.0f + i),
                               33.42f),
                    VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f), 0.16f,
                    1.15f, ScaleColor(palette.gold, 0.65f * furnacePulse));
    }

    // ---- 南の搬入口 ----
    AddChamferedPrism(opaque, 0.0f, -31.0f, 12.0f, 3.0f, 0.0f, 0.45f, 1.0f,
                      palette.concreteDark);
    for (float side : {-1.0f, 1.0f}) {
        AddChamferedPrism(opaque, side * 6.2f, -32.4f, 0.8f, 0.8f, 0.45f, 5.6f,
                          0.3f, palette.concrete);
        AddFaceQuad(glow, VGet(side * 6.2f, 4.6f, -31.55f),
                    VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f), 0.5f,
                    0.08f, ScaleColor(palette.cyan, 0.85f * pulse));
        // 端末キオスク。斜めの画面でサイバーパンク側の記号にする。
        AddChamferedPrism(opaque, side * 8.5f, -27.2f, 0.85f, 0.55f, 0.0f,
                          1.25f, 0.22f, palette.metalDark);
        AddSegmentQuad(glow, VGet(side * 8.5f - 0.62f, 1.32f, -27.55f),
                       VGet(side * 8.5f + 0.62f, 1.32f, -27.55f),
                       VGet(0.0f, 0.55f, -0.45f), 0.42f,
                       ScaleColor(palette.cyan, 0.55f * flicker),
                       ScaleColor(palette.cyan, 0.30f * flicker));
    }
    AddBox(opaque, VGet(-7.0f, 5.1f, -33.1f), VGet(7.0f, 5.9f, -31.7f),
           palette.concreteDark);
    AddFaceQuad(glow, VGet(0.0f, 5.5f, -31.65f), VGet(1.0f, 0.0f, 0.0f),
                VGet(0.0f, 1.0f, 0.0f), 6.4f, 0.09f,
                ScaleColor(palette.magenta, 0.85f * pulse));

    // ---- 配管橋 ----
    for (float side : {-1.0f, 1.0f}) {
        AddChamferedPrism(opaque, side * 17.0f, 2.6f, 0.6f, 0.8f, 0.0f, 6.4f,
                          0.25f, palette.concrete);
        AddSegmentQuad(opaque, VGet(side * 17.0f, 0.4f, 2.6f),
                       VGet(side * 13.5f, 5.8f, 2.6f), VGet(0.0f, 0.0f, 1.0f),
                       0.12f, ScaleColor(palette.metalDark, 1.7f),
                       ScaleColor(palette.metalDark, 1.7f));
        AddCable(opaque, VGet(side * 17.0f, 6.4f, 2.6f),
                 VGet(side * 2.0f, 7.6f, 3.0f), 0.55f, 0.04f,
                 MakeColor(18, 15, 13));
    }
    AddBox(opaque, VGet(-17.6f, 5.8f, 1.8f), VGet(17.6f, 6.05f, 3.4f),
           palette.metalDark);
    for (float x = -17.1f; x <= 17.1f; x += 1.1f) {
        AddFlatQuad(opaque, x, 2.6f, 0.34f, 0.78f, 6.06f,
                    ScaleColor(palette.metalDark, 1.65f));
    }
    AddPipe(opaque, VGet(-17.6f, 6.45f, 2.05f), VGet(17.6f, 6.45f, 2.05f),
            0.30f, ScaleColor(palette.metalDark, 1.5f));
    AddPipe(opaque, VGet(-17.6f, 6.35f, 3.15f), VGet(17.6f, 6.35f, 3.15f),
            0.22f, ScaleColor(palette.concrete, 0.9f));
    AddRailing(-17.6f, 1.85f, 17.6f, 1.85f, 6.05f, palette, opaque, glow);

    // ---- コンテナと設備。リブと扉の継ぎ目で箱らしさを消す ----
    for (const ContainerSpec& container : kContainerSpecs) {
        AddChamferedPrism(opaque, container.centerX, container.centerZ,
                          container.halfWidth, container.halfDepth, 0.0f,
                          container.height, 0.18f,
                          ScaleColor(palette.concreteDark, 1.08f));
        for (int i = 0; i < 7; ++i) {
            const float x = container.centerX - container.halfWidth + 0.4f +
                            i * (container.halfWidth * 2.0f - 0.8f) / 6.0f;
            AddFaceQuad(opaque,
                        VGet(x, container.height * 0.52f,
                             container.centerZ - container.halfDepth - 0.03f),
                        VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f), 0.09f,
                        container.height * 0.44f,
                        ScaleColor(palette.metalDark, 1.65f));
            AddFaceQuad(opaque,
                        VGet(x, container.height * 0.52f,
                             container.centerZ + container.halfDepth + 0.03f),
                        VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f), 0.09f,
                        container.height * 0.44f,
                        ScaleColor(palette.metalDark, 1.45f));
        }
        AddFaceQuad(glow,
                    VGet(container.centerX, container.height - 0.22f,
                         container.centerZ - container.halfDepth - 0.05f),
                    VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                    container.halfWidth * 0.88f, 0.045f,
                    ScaleColor(palette.magenta, 0.55f * pulse));
        AddRustStreak(glow,
                      VGet(container.centerX - container.halfWidth * 0.5f,
                           container.height - 0.1f,
                           container.centerZ - container.halfDepth - 0.06f),
                      VGet(1.0f, 0.0f, 0.0f), 0.4f, container.height * 0.8f,
                      0.55f);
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
    const float halfSize = ActiveHalfSizeInternal();
    // 地表の靄。大きな淡い円盤を重ね、床の光を空気へ滲ませる。
    for (int i = 0; i < 7; ++i) {
        const std::uint32_t seed = 70000u + static_cast<std::uint32_t>(i) * 41u;
        const float drift = std::sin(elapsedSeconds * 0.05f + i * 1.7f) * 3.0f;
        const float hazeRange = std::max(halfSize - 6.0f, 4.0f);
        const float x = HashRange(seed, -hazeRange, hazeRange) + drift;
        const float z = HashRange(seed + 1u, -hazeRange, hazeRange);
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


/// @brief 材質テクスチャの種類。生成順と描画バッファの順を兼ねる。
enum class MaterialKind {
    Concrete,
    FloorPlate,
    RustMetal,
    DarkMetal,
    Grate,
    Hazard,
    Count,
};

constexpr int kMaterialCount = static_cast<int>(MaterialKind::Count);

/// @brief 前フレームの材質面。反射描画と反射の重ね描画で使う。
std::array<std::vector<VERTEX3D>, kMaterialCount> g_materialGeometry;
constexpr int kDefaultTextureSize = 512;
int g_materialTextureSize = kDefaultTextureSize;
float g_materialRoughnessVariation = 1.0f;

/// @brief 周期を持つ値ノイズ。境界で値が一致するためタイル可能。
float PeriodicNoise(float u, float v, int period, std::uint32_t seed)
{
    const float x = u * static_cast<float>(period);
    const float y = v * static_cast<float>(period);
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const auto smooth = [](float rate) {
        return rate * rate * (3.0f - 2.0f * rate);
    };
    const float fx = smooth(x - static_cast<float>(ix));
    const float fy = smooth(y - static_cast<float>(iy));
    const auto lattice = [period, seed](int latticeX, int latticeY) {
        const int wrappedX = ((latticeX % period) + period) % period;
        const int wrappedY = ((latticeY % period) + period) % period;
        return Hash01(seed + static_cast<std::uint32_t>(wrappedX) * 374761393u +
                      static_cast<std::uint32_t>(wrappedY) * 668265263u);
    };
    const float top = lattice(ix, iy) * (1.0f - fx) + lattice(ix + 1, iy) * fx;
    const float bottom =
        lattice(ix, iy + 1) * (1.0f - fx) + lattice(ix + 1, iy + 1) * fx;
    return top * (1.0f - fy) + bottom * fy;
}

/// @brief 複数周期を重ねたノイズ。stretchYが小さいと縦方向へ伸びる。
float FractalNoise(float u, float v, std::uint32_t seed, float stretchY = 1.0f)
{
    float total = 0.0f;
    float weight = 0.0f;
    float amplitude = 0.55f;
    for (int period : {4, 8, 16, 32, 64}) {
        total += amplitude * PeriodicNoise(u, v * stretchY, period,
                                           seed + static_cast<std::uint32_t>(period) * 131u);
        weight += amplitude;
        amplitude *= 0.55f;
    }
    return total / weight;
}

struct MaterialColor {
    float red;
    float green;
    float blue;
};

MaterialColor MixMaterialColor(const MaterialColor& first,
                               const MaterialColor& second, float rate)
{
    const float clamped = std::clamp(rate, 0.0f, 1.0f);
    return {first.red + (second.red - first.red) * clamped,
            first.green + (second.green - first.green) * clamped,
            first.blue + (second.blue - first.blue) * clamped};
}

/// @brief タイル境界のパネル継ぎ目。境界で対称なので繰り返しても目立たない。
float PanelSeam(float u, float v, float width = 0.012f)
{
    const float du = std::min(u, 1.0f - u);
    const float dv = std::min(v, 1.0f - v);
    return std::max(0.0f, 1.0f - std::min(du, dv) / width);
}

/// @brief 四隅のボルト。四隅はタイルで1つに集まる。
float CornerBolt(float u, float v)
{
    const float du = std::min(u, 1.0f - u) - 0.055f;
    const float dv = std::min(v, 1.0f - v) - 0.055f;
    return std::max(0.0f, 1.0f - std::sqrt(du * du + dv * dv) / 0.028f);
}


/// @brief 材質の高さ。法線マップの代わりに、勾配から陰影を焼き込む。
/// @details DxLibの DrawPolygon3D には法線マップを渡す経路が無いため、
///          高さ場の勾配で凹凸の明暗を作り、金属だけ反射光を強める。
float MaterialHeight(MaterialKind kind, float u, float v)
{
    const float grain = FractalNoise(u, v, 101u);
    const float fine = PeriodicNoise(u, v, 128, 777u);
    float height = grain * 0.6f + fine * 0.4f;
    switch (kind) {
    case MaterialKind::Concrete:
        height = grain * 0.8f + fine * 0.5f - PanelSeam(u, v) * 0.8f;
        break;
    case MaterialKind::FloorPlate: {
        const float tread =
            std::abs(std::fmod(u * 8.0f + v * 8.0f, 1.0f) - 0.5f) +
            std::abs(std::fmod(u * 8.0f - v * 8.0f + 8.0f, 1.0f) - 0.5f);
        height = std::max(0.0f, 0.42f - tread) * 1.4f + CornerBolt(u, v) * 1.2f -
                 PanelSeam(u, v, 0.016f) * 1.0f + fine * 0.25f;
        break;
    }
    case MaterialKind::RustMetal:
        height = FractalNoise(u, v, 505u) * 0.9f + fine * 0.6f -
                 PanelSeam(u, v) * 0.6f + CornerBolt(u, v) * 0.7f;
        break;
    case MaterialKind::DarkMetal:
        height = PeriodicNoise(u * 0.06f, v, 64, 707u) * 0.35f +
                 CornerBolt(u, v) * 1.0f - PanelSeam(u, v, 0.014f) * 0.9f;
        break;
    case MaterialKind::Grate: {
        const float cellU = std::fmod(u * 6.0f, 1.0f);
        const float cellV = std::fmod(v * 6.0f, 1.0f);
        const bool isHole = cellU > 0.18f && cellU < 0.82f &&
                            cellV > 0.18f && cellV < 0.82f;
        height = isHole ? -1.2f : 0.55f + fine * 0.2f;
        break;
    }
    case MaterialKind::Hazard:
        height = grain * 0.5f + fine * 0.45f;
        break;
    case MaterialKind::Count:
        break;
    }
    return height;
}

/// @brief 材質ごとの粗さ。0に近いほど金属らしく鋭く光る。
/// @brief 凹凸陰影の倍率。テクスチャ生成時にだけ読む。
float g_materialReliefScale = 1.0f;

float MaterialRoughness(MaterialKind kind)
{
    switch (kind) {
    case MaterialKind::Concrete: return 0.95f;
    case MaterialKind::FloorPlate: return 0.42f;
    case MaterialKind::RustMetal: return 0.82f;
    case MaterialKind::DarkMetal: return 0.30f;
    case MaterialKind::Grate: return 0.55f;
    case MaterialKind::Hazard: return 0.70f;
    case MaterialKind::Count: return 1.0f;
    }
    return 1.0f;
}

/// @brief 材質テクスチャ1画素分の色。tools/generate_arena_textures.py と同じ考え方。
MaterialColor MaterialPixel(MaterialKind kind, float u, float v)
{
    const float grain = FractalNoise(u, v, 101u);
    const float fine = PeriodicNoise(u, v, 128, 777u);
    const float blotch = FractalNoise(u, v, 202u);
    MaterialColor color{0.0f, 0.0f, 0.0f};
    switch (kind) {
    case MaterialKind::Concrete: {
        color = MixMaterialColor({92, 86, 78}, {138, 130, 118}, grain);
        color = MixMaterialColor(color, {70, 64, 58},
                                 std::max(0.0f, blotch - 0.58f) * 1.5f);
        color = MixMaterialColor(
            color, {118, 92, 66},
            std::max(0.0f, FractalNoise(u, v, 303u) - 0.62f) * 1.2f);
        color = MixMaterialColor(color, {52, 48, 44},
                                 std::max(0.0f, fine - 0.78f) * 2.2f);
        const float ridge = 1.0f - std::abs(2.0f * FractalNoise(u, v, 404u) - 1.0f);
        color = MixMaterialColor(color, {58, 54, 50},
                                 std::max(0.0f, ridge - 0.965f) * 9.0f);
        color = MixMaterialColor(color, {48, 45, 42}, PanelSeam(u, v) * 0.55f);
        break;
    }
    case MaterialKind::FloorPlate: {
        color = MixMaterialColor({58, 60, 62}, {96, 98, 100}, grain);
        const float tread =
            std::abs(std::fmod(u * 8.0f + v * 8.0f, 1.0f) - 0.5f) +
            std::abs(std::fmod(u * 8.0f - v * 8.0f + 8.0f, 1.0f) - 0.5f);
        color = MixMaterialColor(color, {126, 128, 130},
                                 std::max(0.0f, 0.42f - tread) * 1.1f);
        color = MixMaterialColor(color, {112, 74, 48},
                                 std::max(0.0f, blotch - 0.60f) * 1.35f);
        color = MixMaterialColor(color, {34, 34, 36},
                                 PanelSeam(u, v, 0.016f) * 0.8f);
        color = MixMaterialColor(color, {150, 152, 154}, CornerBolt(u, v) * 0.75f);
        color = MixMaterialColor(color, {40, 40, 42},
                                 std::max(0.0f, fine - 0.82f) * 1.8f);
        break;
    }
    case MaterialKind::RustMetal: {
        color = MixMaterialColor({74, 66, 60}, {112, 100, 90}, grain);
        const float rust = FractalNoise(u, v, 505u);
        color = MixMaterialColor(color, {128, 70, 38},
                                 std::max(0.0f, rust - 0.48f) * 1.7f);
        color = MixMaterialColor(color, {86, 44, 26},
                                 std::max(0.0f, rust - 0.68f) * 2.0f);
        const float streak = FractalNoise(u, v, 606u, 0.18f);
        color = MixMaterialColor(color, {66, 40, 28},
                                 std::max(0.0f, streak - 0.60f) * 1.1f);
        color = MixMaterialColor(color, {44, 38, 34},
                                 std::max(0.0f, fine - 0.80f) * 2.0f);
        color = MixMaterialColor(color, {40, 36, 33}, PanelSeam(u, v) * 0.45f);
        color = MixMaterialColor(color, {140, 132, 122}, CornerBolt(u, v) * 0.45f);
        break;
    }
    case MaterialKind::DarkMetal: {
        const float brushed = PeriodicNoise(u * 0.06f, v, 64, 707u);
        color = MixMaterialColor({54, 56, 58}, {94, 97, 100},
                                 0.35f * grain + 0.65f * brushed);
        color = MixMaterialColor(color, {96, 70, 50},
                                 std::max(0.0f, blotch - 0.66f) * 1.1f);
        color = MixMaterialColor(color, {30, 34, 40},
                                 PanelSeam(u, v, 0.014f) * 0.75f);
        color = MixMaterialColor(color, {148, 156, 164}, CornerBolt(u, v) * 0.7f);
        const float scratch =
            1.0f - std::abs(2.0f * PeriodicNoise(u * 0.05f, v, 32, 808u) - 1.0f);
        color = MixMaterialColor(color, {130, 138, 146},
                                 std::max(0.0f, scratch - 0.96f) * 8.0f);
        break;
    }
    case MaterialKind::Grate: {
        color = MixMaterialColor({46, 50, 52}, {86, 92, 94}, grain);
        const float cellU = std::fmod(u * 6.0f, 1.0f);
        const float cellV = std::fmod(v * 6.0f, 1.0f);
        if (cellU > 0.18f && cellU < 0.82f && cellV > 0.18f && cellV < 0.82f) {
            color = MixMaterialColor({12, 13, 14}, {30, 32, 34}, fine);
        } else {
            const float edge = std::min(std::min(cellU, 1.0f - cellU),
                                        std::min(cellV, 1.0f - cellV));
            color = MixMaterialColor(color, {138, 144, 146},
                                     std::max(0.0f, 0.10f - edge) * 3.0f);
            color = MixMaterialColor(color, {104, 68, 42},
                                     std::max(0.0f, blotch - 0.62f) * 1.2f);
        }
        break;
    }
    case MaterialKind::Hazard: {
        const float stripe = std::fmod((u + v) * 4.0f, 1.0f);
        color = stripe < 0.5f ? MaterialColor{146, 108, 30}
                              : MaterialColor{40, 38, 36};
        color = MixMaterialColor(color, {96, 88, 78},
                                 std::max(0.0f, grain - 0.52f) * 1.35f);
        color = MixMaterialColor(color, {70, 48, 34},
                                 std::max(0.0f, blotch - 0.62f) * 1.3f);
        color = MixMaterialColor(color, {52, 50, 48},
                                 std::max(0.0f, fine - 0.84f) * 2.4f);
        break;
    }
    case MaterialKind::Count:
        break;
    }
    // 高さ勾配を斜め光で陰影化し、凹凸が読めるようにする。
    // 金属は勾配の峰へ白い反射を足し、コンクリートは matte のままにする。
    const float kStep = 1.0f / static_cast<float>(g_materialTextureSize);
    const float heightHere = MaterialHeight(kind, u, v);
    const float gradU =
        MaterialHeight(kind, std::fmod(u + kStep, 1.0f), v) - heightHere;
    const float gradV =
        MaterialHeight(kind, u, std::fmod(v + kStep, 1.0f)) - heightHere;
    const float relief =
        -(gradU * 0.8f + gradV * 0.6f) * 2.4f * g_materialReliefScale;
    // 粗さは材質ごとに均一にせず、斑と細かい粒でむらを作る。
    // つやのある部分と matte な部分が混ざり、反射の読みが増える。
    const float roughness = std::clamp(
        MaterialRoughness(kind) +
            (blotch - 0.5f) * 0.45f * g_materialRoughnessVariation +
            (fine - 0.5f) * 0.20f * g_materialRoughnessVariation,
        0.05f, 1.0f);
    const float specular =
        std::max(0.0f, relief) * (1.0f - roughness) * 90.0f;
    const float shade = std::clamp(
        0.92f + 0.16f * fine + relief * 0.55f +
            (0.5f - roughness) * 0.08f * g_materialRoughnessVariation,
        0.45f, 1.45f);
    return {color.red * shade + specular,
            color.green * shade + specular,
            color.blue * shade + specular * 1.05f};
}

/// @brief 材質テクスチャをBMPとしてメモリ上で組み立て、画像ハンドルにする。
/// @details 画像ファイルを置かなくても動くよう、起動時に一度だけ生成する。
///          失敗した材質があれば全体を無効にし、頂点色描画へ戻す。
const std::array<int, kMaterialCount>& MaterialTextures(
    float reliefScale, int textureSize, float roughnessVariation)
{
    static std::array<int, kMaterialCount> handles{};
    static bool attempted = false;
    static float generatedReliefScale = -1.0f;
    static int generatedTextureSize = 0;
    static float generatedRoughnessVariation = -1.0f;
    const float clampedRelief = std::clamp(reliefScale, 0.0f, 2.0f);
    const int normalizedTextureSize = textureSize >= 1024 ? 1024
                                      : textureSize >= 512 ? 512
                                                           : 256;
    const float clampedRoughnessVariation =
        std::clamp(roughnessVariation, 0.0f, 2.0f);
    if (attempted &&
        std::abs(clampedRelief - generatedReliefScale) < 0.05f &&
        normalizedTextureSize == generatedTextureSize &&
        std::abs(clampedRoughnessVariation -
                 generatedRoughnessVariation) < 0.05f) {
        return handles;
    }
    // 凹凸・解像度・粗さのむらが変わったら作り直す。生成は一度きりで、
    // 既定512pxでも6材質分だけのため、毎フレームの負荷にはならない。
    for (int& handle : handles) {
        if (handle != -1) {
            DeleteGraph(handle);
            handle = -1;
        }
    }
    attempted = true;
    generatedReliefScale = clampedRelief;
    generatedTextureSize = normalizedTextureSize;
    generatedRoughnessVariation = clampedRoughnessVariation;
    g_materialReliefScale = clampedRelief;
    g_materialTextureSize = normalizedTextureSize;
    g_materialRoughnessVariation = clampedRoughnessVariation;
    const int kTextureSize = normalizedTextureSize;
    handles.fill(-1);
    constexpr int kHeaderSize = 54;
    const int kRowBytes = kTextureSize * 3;
    std::vector<unsigned char> bmp(
        static_cast<std::size_t>(kHeaderSize + kRowBytes * kTextureSize), 0);
    const auto write16 = [&bmp](int offset, int value) {
        bmp[static_cast<std::size_t>(offset)] =
            static_cast<unsigned char>(value & 0xFF);
        bmp[static_cast<std::size_t>(offset + 1)] =
            static_cast<unsigned char>((value >> 8) & 0xFF);
    };
    const auto write32 = [&bmp](int offset, int value) {
        for (int i = 0; i < 4; ++i) {
            bmp[static_cast<std::size_t>(offset + i)] =
                static_cast<unsigned char>((value >> (i * 8)) & 0xFF);
        }
    };
    bmp[0] = 'B';
    bmp[1] = 'M';
    write32(2, static_cast<int>(bmp.size()));
    write32(10, kHeaderSize);
    write32(14, 40);
    write32(18, kTextureSize);
    write32(22, kTextureSize);
    write16(26, 1);
    write16(28, 24);
    write32(34, kRowBytes * kTextureSize);
    for (int material = 0; material < kMaterialCount; ++material) {
        const MaterialKind kind = static_cast<MaterialKind>(material);
        for (int y = 0; y < kTextureSize; ++y) {
            // BMPは下の行から書く。UVの向きと合わせるため反転して入れる。
            const int sourceY = kTextureSize - 1 - y;
            unsigned char* row = bmp.data() + kHeaderSize + y * kRowBytes;
            for (int x = 0; x < kTextureSize; ++x) {
                const MaterialColor color = MaterialPixel(
                    kind, static_cast<float>(x) / kTextureSize,
                    static_cast<float>(sourceY) / kTextureSize);
                row[x * 3 + 0] = static_cast<unsigned char>(
                    std::clamp(static_cast<int>(color.blue), 0, 255));
                row[x * 3 + 1] = static_cast<unsigned char>(
                    std::clamp(static_cast<int>(color.green), 0, 255));
                row[x * 3 + 2] = static_cast<unsigned char>(
                    std::clamp(static_cast<int>(color.red), 0, 255));
            }
        }
        handles[static_cast<std::size_t>(material)] =
            CreateGraphFromMem(bmp.data(), static_cast<int>(bmp.size()));
        if (handles[static_cast<std::size_t>(material)] == -1) {
            for (int& handle : handles) {
                if (handle != -1) {
                    DeleteGraph(handle);
                }
                handle = -1;
            }
            break;
        }
    }
    return handles;
}

/// @brief 材質面の組み立てに使う設定とバッファ。
struct MaterialContext {
    const Palette& palette;
    const TuningValues& tuning;
    float elapsedSeconds;
    std::array<std::vector<VERTEX3D>, kMaterialCount>& surfaces;
    std::vector<VERTEX3D>& shadow;
    std::vector<VERTEX3D>& glow;
};

/// @brief 面の向きと設定から、頂点色として掛ける光の色と明るさを求める。
/// @details DxLibのライティングはモデル全体へ影響するため使わず、
///          方向光と環境光の近似を頂点色へ焼き込む。
COLOR_U8 SurfaceLightColor(const MaterialContext& context, const VECTOR& normal,
                           float heightRate)
{
    const LightsTuning& lights = context.tuning.lights;
    const float yaw = lights.directionalYawDegrees * DX_PI_F / 180.0f;
    const float pitch = lights.directionalPitchDegrees * DX_PI_F / 180.0f;
    const VECTOR toLight = VGet(std::sin(yaw) * std::cos(pitch),
                                std::sin(pitch),
                                std::cos(yaw) * std::cos(pitch));
    const float diffuse = std::max(VDot(normal, toLight), 0.0f);
    float shade = 0.42f * lights.ambientIntensity +
                  0.62f * lights.directionalIntensity * diffuse;
    // 足元ほど暗くし、壁際や段差の接地感を出す。
    shade *= 0.72f + 0.28f * std::clamp(heightRate, 0.0f, 1.0f);
    shade = std::clamp(shade, 0.18f, 1.12f);
    const float alpha = context.tuning.arena.textureStrength * 255.0f;
    return GetColorU8(
        std::clamp(static_cast<int>(255.0f * shade *
                                    (0.55f + 0.45f * lights.directionalColor.red / 255.0f)),
                   0, 255),
        std::clamp(static_cast<int>(255.0f * shade *
                                    (0.55f + 0.45f * lights.directionalColor.green / 255.0f)),
                   0, 255),
        std::clamp(static_cast<int>(255.0f * shade *
                                    (0.55f + 0.45f * lights.directionalColor.blue / 255.0f)),
                   0, 255),
        std::clamp(static_cast<int>(alpha), 0, 255));
}

/// @brief UV付き四角形を材質バッファへ追加する。
void AddTexturedQuad(MaterialContext& context, MaterialKind kind,
                     const VECTOR& position0, const VECTOR& position1,
                     const VECTOR& position2, const VECTOR& position3,
                     const VECTOR& normal, float u0, float v0, float u1,
                     float v1, float heightRate0, float heightRate1)
{
    if (!context.tuning.arena.texturesEnabled ||
        context.tuning.arena.textureStrength <= 0.01f) {
        return;
    }
    std::vector<VERTEX3D>& geometry =
        context.surfaces[static_cast<std::size_t>(kind)];
    const VECTOR positions[4] = {position0, position1, position2, position3};
    const float us[4] = {u0, u1, u1, u0};
    const float vs[4] = {v1, v1, v0, v0};
    const float rates[4] = {heightRate0, heightRate0, heightRate1, heightRate1};
    const int indices[6] = {0, 1, 2, 0, 2, 3};
    for (int index : indices) {
        VERTEX3D vertex{};
        vertex.pos = positions[index];
        vertex.norm = normal;
        vertex.dif = SurfaceLightColor(context, normal, rates[index]);
        // 反射光は材質の粗さで変える。暗い金属と床鋼板だけ鋭く光らせ、
        // コンクリートと錆はほぼ光らせない。凹凸の強さでも倍率を掛ける。
        const float specularRate =
            (1.0f - MaterialRoughness(kind)) *
            std::clamp(context.tuning.arena.materialSpecularStrength, 0.0f,
                       2.0f) *
            std::clamp(context.tuning.arena.materialReliefStrength, 0.0f,
                       2.0f);
        const int specular = std::clamp(
            static_cast<int>(150.0f * specularRate), 0, 255);
        vertex.spc = GetColorU8(specular, specular,
                                std::clamp(specular + specular / 8, 0, 255),
                                255);
        vertex.u = us[index];
        vertex.v = vs[index];
        vertex.su = vertex.sv = 0.0f;
        geometry.push_back(vertex);
    }
}

/// @brief 平面を実寸のタイルで割って材質を貼る。UVは0〜1の範囲に収める。
void AddTexturedPlane(MaterialContext& context, MaterialKind kind,
                      const VECTOR& origin, const VECTOR& right,
                      const VECTOR& up, float width, float height,
                      float tileSize)
{
    VECTOR normal = VCross(right, up);
    const float normalLength = VSize(normal);
    if (normalLength < 0.001f || width <= 0.0f || height <= 0.0f) {
        return;
    }
    normal = VScale(normal, 1.0f / normalLength);
    const int columns = std::max(1, static_cast<int>(std::ceil(width / tileSize)));
    const int rows = std::max(1, static_cast<int>(std::ceil(height / tileSize)));
    for (int row = 0; row < rows; ++row) {
        const float y0 = height * row / rows;
        const float y1 = height * (row + 1) / rows;
        for (int column = 0; column < columns; ++column) {
            const float x0 = width * column / columns;
            const float x1 = width * (column + 1) / columns;
            const auto point = [&](float x, float y) {
                return VAdd(origin, VAdd(VScale(right, x), VScale(up, y)));
            };
            AddTexturedQuad(context, kind, point(x0, y0), point(x1, y0),
                            point(x1, y1), point(x0, y1), normal, 0.0f, 0.0f,
                            (x1 - x0) / tileSize, (y1 - y0) / tileSize,
                            y0 / height, y1 / height);
        }
    }
}

/// @brief 床面へ材質を貼る。台やスロープの下は貼らない指定もできる。
void AddTexturedFloor(MaterialContext& context, MaterialKind kind,
                      float minimumX, float maximumX, float minimumZ,
                      float maximumZ, float y, float tileSize,
                      bool skipCovered)
{
    const int columns = std::max(
        1, static_cast<int>(std::ceil((maximumX - minimumX) / tileSize)));
    const int rows = std::max(
        1, static_cast<int>(std::ceil((maximumZ - minimumZ) / tileSize)));
    for (int row = 0; row < rows; ++row) {
        const float z0 = minimumZ + (maximumZ - minimumZ) * row / rows;
        const float z1 = minimumZ + (maximumZ - minimumZ) * (row + 1) / rows;
        for (int column = 0; column < columns; ++column) {
            const float x0 = minimumX + (maximumX - minimumX) * column / columns;
            const float x1 =
                minimumX + (maximumX - minimumX) * (column + 1) / columns;
            if (skipCovered) {
                const float centerX = (x0 + x1) * 0.5f;
                const float centerZ = (z0 + z1) * 0.5f;
                bool covered = false;
                for (const Platform& platform : kPlatforms) {
                    if (platform.isSolid &&
                        IsInsideRect(centerX, centerZ, platform.minimumX,
                                     platform.maximumX, platform.minimumZ,
                                     platform.maximumZ)) {
                        covered = true;
                    }
                }
                for (const Ramp& ramp : kRamps) {
                    if (IsInRamp(centerX, centerZ, ramp)) {
                        covered = true;
                    }
                }
                if (covered) {
                    continue;
                }
            }
            AddTexturedQuad(context, kind, VGet(x0, y, z0), VGet(x1, y, z0),
                            VGet(x1, y, z1), VGet(x0, y, z1),
                            VGet(0.0f, 1.0f, 0.0f), 0.0f, 0.0f,
                            (x1 - x0) / tileSize, (z1 - z0) / tileSize, 1.0f,
                            1.0f);
        }
    }
}

/// @brief 箱の側面と上面へ材質を貼る。
void AddTexturedBox(MaterialContext& context, MaterialKind sideKind,
                    MaterialKind topKind, const VECTOR& minimum,
                    const VECTOR& maximum, float tileSize)
{
    constexpr float kOffset = 0.02f;
    const float width = maximum.x - minimum.x;
    const float depth = maximum.z - minimum.z;
    const float height = maximum.y - minimum.y;
    AddTexturedPlane(context, sideKind,
                     VGet(minimum.x, minimum.y, minimum.z - kOffset),
                     VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f), width,
                     height, tileSize);
    AddTexturedPlane(context, sideKind,
                     VGet(maximum.x, minimum.y, maximum.z + kOffset),
                     VGet(-1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f), width,
                     height, tileSize);
    AddTexturedPlane(context, sideKind,
                     VGet(maximum.x + kOffset, minimum.y, minimum.z),
                     VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 1.0f, 0.0f), depth,
                     height, tileSize);
    AddTexturedPlane(context, sideKind,
                     VGet(minimum.x - kOffset, minimum.y, maximum.z),
                     VGet(0.0f, 0.0f, -1.0f), VGet(0.0f, 1.0f, 0.0f), depth,
                     height, tileSize);
    AddTexturedFloor(context, topKind, minimum.x, maximum.x, minimum.z,
                     maximum.z, maximum.y + kOffset, tileSize, false);
}

/// @brief 配管やタンクへ材質を貼る。円周方向は1タイル、長さ方向は実寸で割る。
void AddTexturedCylinder(MaterialContext& context, MaterialKind kind,
                         const VECTOR& from, const VECTOR& to, float radius)
{
    VECTOR axis = VSub(to, from);
    const float length = VSize(axis);
    if (length < 0.01f) {
        return;
    }
    axis = VScale(axis, 1.0f / length);
    VECTOR side = VCross(axis, VGet(0.0f, 1.0f, 0.0f));
    if (VSize(side) < 0.01f) {
        side = VCross(axis, VGet(1.0f, 0.0f, 0.0f));
    }
    side = VScale(side, 1.0f / VSize(side));
    const VECTOR up = VCross(side, axis);
    constexpr int kSegments = 14;
    const int bands = std::max(1, static_cast<int>(std::ceil(length / 2.0f)));
    const auto point = [&](float along, float angle) {
        const VECTOR radial =
            VAdd(VScale(side, std::cos(angle)), VScale(up, std::sin(angle)));
        return VAdd(VAdd(from, VScale(axis, along)), VScale(radial, radius));
    };
    for (int band = 0; band < bands; ++band) {
        const float along0 = length * band / bands;
        const float along1 = length * (band + 1) / bands;
        for (int segment = 0; segment < kSegments; ++segment) {
            const float angle0 = DX_PI_F * 2.0f * segment / kSegments;
            const float angle1 = DX_PI_F * 2.0f * (segment + 1) / kSegments;
            const float midAngle = (angle0 + angle1) * 0.5f;
            const VECTOR normal =
                VAdd(VScale(side, std::cos(midAngle)),
                     VScale(up, std::sin(midAngle)));
            AddTexturedQuad(context, kind, point(along0, angle0),
                            point(along0, angle1), point(along1, angle1),
                            point(along1, angle0), normal,
                            static_cast<float>(segment) / kSegments, 0.0f,
                            static_cast<float>(segment + 1) / kSegments,
                            (along1 - along0) / 2.0f, 0.6f, 1.0f);
        }
    }
}

/// @brief アルファ付きの暗がり四角形。壁際や台の足元のAOに使う。
void AddShadowQuad(std::vector<VERTEX3D>& geometry, const VECTOR& position0,
                   const VECTOR& position1, const VECTOR& position2,
                   const VECTOR& position3, int alpha0, int alpha1)
{
    const VECTOR positions[4] = {position0, position1, position2, position3};
    const int alphas[4] = {alpha0, alpha0, alpha1, alpha1};
    const int indices[6] = {0, 1, 2, 0, 2, 3};
    for (int index : indices) {
        VERTEX3D vertex{};
        vertex.pos = positions[index];
        vertex.norm = VGet(0.0f, 1.0f, 0.0f);
        vertex.dif = GetColorU8(8, 6, 5, std::clamp(alphas[index], 0, 255));
        vertex.spc = GetColorU8(0, 0, 0, 0);
        vertex.u = vertex.v = vertex.su = vertex.sv = 0.0f;
        geometry.push_back(vertex);
    }
}

/// @brief 床の暗がり円盤。接地感と油だまりに使う。
void AddShadowDisc(std::vector<VERTEX3D>& geometry, float centerX, float y,
                   float centerZ, float radius, int centerAlpha)
{
    constexpr int kSegments = 20;
    for (int i = 0; i < kSegments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / kSegments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / kSegments;
        const VECTOR center = VGet(centerX, y, centerZ);
        const VECTOR point0 = VGet(centerX + std::cos(angle0) * radius, y,
                                   centerZ + std::sin(angle0) * radius);
        const VECTOR point1 = VGet(centerX + std::cos(angle1) * radius, y,
                                   centerZ + std::sin(angle1) * radius);
        const VECTOR positions[3] = {center, point0, point1};
        const int alphas[3] = {centerAlpha, 0, 0};
        for (int index = 0; index < 3; ++index) {
            VERTEX3D vertex{};
            vertex.pos = positions[index];
            vertex.norm = VGet(0.0f, 1.0f, 0.0f);
            vertex.dif = GetColorU8(8, 6, 5, std::clamp(alphas[index], 0, 255));
            vertex.spc = GetColorU8(0, 0, 0, 0);
            vertex.u = vertex.v = vertex.su = vertex.sv = 0.0f;
            geometry.push_back(vertex);
        }
    }
}

/// @brief 材質面・光だまり・暗がりを組み立てる。
void BuildMaterialSurfaces(MaterialContext& context)
{
    const Palette& palette = context.palette;
    const float pulse = 0.85f + 0.15f * std::sin(context.elapsedSeconds * 2.4f);
    const float emergency = context.tuning.lights.emergencyLightIntensity;
    const float shadowStrength = context.tuning.lights.contactShadowStrength;
    const float wetness = context.tuning.arena.wetness;
    const float bakedOcclusion = std::clamp(
        context.tuning.lights.bakedOcclusionStrength, 0.0f, 2.0f);
    const int aoAlpha = static_cast<int>(
        105.0f * shadowStrength * bakedOcclusion);
    // 壁際の帯は濃さに合わせて少し広げ、隅へ向けて二段で沈める。
    const float aoWidth = 1.5f * (0.65f + 0.35f * bakedOcclusion);
    const int aoInnerAlpha = static_cast<int>(aoAlpha * 0.75f);

    if (IsTutorialYard()) {
        // 練習場の材質面。床と境界壁だけに絞り、本編の台・スロープ・
        // コンテナの材質が平坦な床の上へ残らないようにする。
        const float halfSize = TutorialHalfSize();
        AddTexturedFloor(context, MaterialKind::FloorPlate, -halfSize,
                         halfSize, -halfSize, halfSize, 0.012f, 2.0f, true);
        // 中央レーンの両側はコンクリート、壁際は格子の排水帯にする。
        AddTexturedFloor(context, MaterialKind::Concrete, -halfSize, -6.0f,
                         -halfSize, halfSize, 0.02f, 2.0f, true);
        AddTexturedFloor(context, MaterialKind::Concrete, 6.0f, halfSize,
                         -halfSize, halfSize, 0.02f, 2.0f, true);
        AddTexturedFloor(context, MaterialKind::Grate, -halfSize,
                         -halfSize + 1.6f, -halfSize, halfSize, 0.032f, 1.4f,
                         false);
        AddTexturedFloor(context, MaterialKind::Grate, halfSize - 1.6f,
                         halfSize, -halfSize, halfSize, 0.032f, 1.4f, false);
        // 境界壁の内側面と足元の危険表示。
        AddTexturedPlane(context, MaterialKind::Concrete,
                         VGet(-halfSize, 0.0f, halfSize - 0.02f),
                         VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                         halfSize * 2.0f, kWallHeight, 2.0f);
        AddTexturedPlane(context, MaterialKind::Concrete,
                         VGet(halfSize, 0.0f, -halfSize + 0.02f),
                         VGet(-1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                         halfSize * 2.0f, kWallHeight, 2.0f);
        AddTexturedPlane(context, MaterialKind::Concrete,
                         VGet(halfSize - 0.02f, 0.0f, halfSize),
                         VGet(0.0f, 0.0f, -1.0f), VGet(0.0f, 1.0f, 0.0f),
                         halfSize * 2.0f, kWallHeight, 2.0f);
        AddTexturedPlane(context, MaterialKind::Concrete,
                         VGet(-halfSize + 0.02f, 0.0f, -halfSize),
                         VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 1.0f, 0.0f),
                         halfSize * 2.0f, kWallHeight, 2.0f);
        AddTexturedPlane(context, MaterialKind::Hazard,
                         VGet(-halfSize, 0.14f, halfSize - 0.17f),
                         VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                         halfSize * 2.0f, 0.36f, 0.72f);
        AddTexturedPlane(context, MaterialKind::Hazard,
                         VGet(halfSize, 0.14f, -halfSize + 0.17f),
                         VGet(-1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                         halfSize * 2.0f, 0.36f, 0.72f);
        AddTexturedPlane(context, MaterialKind::Hazard,
                         VGet(halfSize - 0.17f, 0.14f, halfSize),
                         VGet(0.0f, 0.0f, -1.0f), VGet(0.0f, 1.0f, 0.0f),
                         halfSize * 2.0f, 0.36f, 0.72f);
        AddTexturedPlane(context, MaterialKind::Hazard,
                         VGet(-halfSize + 0.17f, 0.14f, -halfSize),
                         VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 1.0f, 0.0f),
                         halfSize * 2.0f, 0.36f, 0.72f);
        // 標識柱の材質と足元の暗がり。
        for (const TutorialPost& post : TutorialPosts()) {
            AddTexturedBox(
                context, MaterialKind::Concrete, MaterialKind::DarkMetal,
                VGet(post.centerX - kTutorialPostHalfSize * 0.82f, 0.0f,
                     post.centerZ - kTutorialPostHalfSize * 0.82f),
                VGet(post.centerX + kTutorialPostHalfSize * 0.82f,
                     kTutorialPostHeight,
                     post.centerZ + kTutorialPostHalfSize * 0.82f),
                1.2f);
            AddShadowDisc(context.shadow, post.centerX, 0.035f, post.centerZ,
                          0.7f + 0.3f * bakedOcclusion, aoAlpha);
        }
        // 壁際の暗がり。
        AddShadowQuad(context.shadow, VGet(-halfSize, 0.04f, halfSize),
                      VGet(halfSize, 0.04f, halfSize),
                      VGet(halfSize, 0.04f, halfSize - aoWidth),
                      VGet(-halfSize, 0.04f, halfSize - aoWidth), aoAlpha, 0);
        AddShadowQuad(context.shadow, VGet(halfSize, 0.04f, -halfSize),
                      VGet(-halfSize, 0.04f, -halfSize),
                      VGet(-halfSize, 0.04f, -halfSize + aoWidth),
                      VGet(halfSize, 0.04f, -halfSize + aoWidth), aoAlpha, 0);
        AddShadowQuad(context.shadow, VGet(halfSize, 0.04f, halfSize),
                      VGet(halfSize, 0.04f, -halfSize),
                      VGet(halfSize - aoWidth, 0.04f, -halfSize),
                      VGet(halfSize - aoWidth, 0.04f, halfSize), aoAlpha, 0);
        AddShadowQuad(context.shadow, VGet(-halfSize, 0.04f, -halfSize),
                      VGet(-halfSize, 0.04f, halfSize),
                      VGet(-halfSize + aoWidth, 0.04f, halfSize),
                      VGet(-halfSize + aoWidth, 0.04f, -halfSize), aoAlpha, 0);
        // 内側にもう一段狭く濃い帯を重ね、壁際から床へ滑らかに抜ける。
        AddShadowQuad(context.shadow, VGet(-halfSize, 0.042f, halfSize),
                      VGet(halfSize, 0.042f, halfSize),
                      VGet(halfSize, 0.042f, halfSize - aoWidth * 0.45f),
                      VGet(-halfSize, 0.042f, halfSize - aoWidth * 0.45f),
                      aoInnerAlpha, 0);
        AddShadowQuad(context.shadow, VGet(halfSize, 0.042f, -halfSize),
                      VGet(-halfSize, 0.042f, -halfSize),
                      VGet(-halfSize, 0.042f, -halfSize + aoWidth * 0.45f),
                      VGet(halfSize, 0.042f, -halfSize + aoWidth * 0.45f),
                      aoInnerAlpha, 0);
        AddShadowQuad(context.shadow, VGet(halfSize, 0.042f, halfSize),
                      VGet(halfSize, 0.042f, -halfSize),
                      VGet(halfSize - aoWidth * 0.45f, 0.042f, -halfSize),
                      VGet(halfSize - aoWidth * 0.45f, 0.042f, halfSize),
                      aoInnerAlpha, 0);
        AddShadowQuad(context.shadow, VGet(-halfSize, 0.042f, -halfSize),
                      VGet(-halfSize, 0.042f, halfSize),
                      VGet(-halfSize + aoWidth * 0.45f, 0.042f, halfSize),
                      VGet(-halfSize + aoWidth * 0.45f, 0.042f, -halfSize),
                      aoInnerAlpha, 0);
        // 四隅は両側の壁から遮蔽を受けるため、円盤でさらに沈める。
        for (float cornerX : {-halfSize + 0.6f, halfSize - 0.6f}) {
            for (float cornerZ : {-halfSize + 0.6f, halfSize - 0.6f}) {
                AddShadowDisc(context.shadow, cornerX, 0.044f, cornerZ,
                              aoWidth * 1.15f, aoInnerAlpha);
            }
        }
        // 的の輪と開始位置の光だまり。濡れた床の反射も本編と同じ強さ。
        const struct {
            float x;
            float z;
            float radius;
            COLOR_U8 color;
        } kYardLightPools[] = {
            {0.0f, -16.0f, 4.5f, palette.cyan},
            {0.0f, -2.0f, 6.0f, palette.gold},
            {0.0f, 10.0f, 5.0f, palette.cyan},
            {-halfSize + 5.0f, halfSize - 5.0f, 4.5f, palette.magenta},
            {halfSize - 5.0f, halfSize - 5.0f, 4.5f, palette.cyan},
        };
        for (const auto& pool : kYardLightPools) {
            AddFlatDisc(context.glow, pool.x, 0.045f, pool.z, pool.radius,
                        ScaleColor(pool.color, 0.14f * emergency * pulse),
                        MakeColor(0, 0, 0), 28);
            if (wetness > 0.01f) {
                const VECTOR from = VGet(pool.x, 0.055f, pool.z);
                const VECTOR to =
                    VGet(pool.x * 0.45f, 0.055f, pool.z * 0.45f);
                AddFlatSegment(
                    context.glow, from, to, pool.radius * 0.14f,
                    ScaleColor(pool.color, 0.18f * wetness * emergency),
                    MakeColor(0, 0, 0));
            }
        }
        return;
    }

    // 床。区画で材質を変え、西の排水帯は格子にする。
    AddTexturedFloor(context, MaterialKind::FloorPlate, -Arena::kHalfSize,
                     Arena::kHalfSize, -Arena::kHalfSize, Arena::kHalfSize,
                     0.012f, 2.125f, true);
    AddTexturedFloor(context, MaterialKind::Grate, -17.8f, -12.2f, -23.5f,
                     23.5f, 0.032f, 1.4f, false);
    AddTexturedFloor(context, MaterialKind::Concrete, -Arena::kHalfSize,
                     -18.0f, -Arena::kHalfSize, Arena::kHalfSize, 0.02f,
                     2.125f, true);

    // 台の上面とスロープ。
    AddTexturedFloor(context, MaterialKind::DarkMetal, -7.6f, 7.6f, -6.6f,
                     10.6f, 1.215f, 1.9f, false);
    AddTexturedFloor(context, MaterialKind::Grate, 20.1f, 30.9f, -17.9f,
                     17.9f, 2.42f, 1.8f, false);
    AddTexturedFloor(context, MaterialKind::RustMetal, -30.4f, -21.6f, -1.4f,
                     19.4f, 1.615f, 2.0f, false);
    AddTexturedFloor(context, MaterialKind::Concrete, -17.4f, 17.4f, 24.6f,
                     33.4f, 0.815f, 2.125f, false);
    AddTexturedFloor(context, MaterialKind::FloorPlate, -11.4f, 11.4f, -33.4f,
                     -28.6f, 0.465f, 1.9f, false);
    for (const Ramp& ramp : kRamps) {
        const float width = ramp.maximumX - ramp.minimumX;
        const float depth = ramp.maximumZ - ramp.minimumZ;
        const int columns = std::max(1, static_cast<int>(std::ceil(width / 1.75f)));
        const int rows = std::max(1, static_cast<int>(std::ceil(depth / 1.75f)));
        for (int row = 0; row < rows; ++row) {
            const float z0 = ramp.minimumZ + depth * row / rows;
            const float z1 = ramp.minimumZ + depth * (row + 1) / rows;
            for (int column = 0; column < columns; ++column) {
                const float x0 = ramp.minimumX + width * column / columns;
                const float x1 = ramp.minimumX + width * (column + 1) / columns;
                const auto corner = [&ramp](float x, float z) {
                    return VGet(x, RampHeight(ramp, x, z) + 0.02f, z);
                };
                VECTOR normal = VGet(0.0f, 1.0f, 0.0f);
                if (ramp.axis == 0) {
                    normal = VGet(0.0f, depth,
                                  -(ramp.heightAtMaximum - ramp.heightAtMinimum));
                } else {
                    normal = VGet(-(ramp.heightAtMaximum - ramp.heightAtMinimum),
                                  width, 0.0f);
                }
                normal = VScale(normal, 1.0f / VSize(normal));
                AddTexturedQuad(context, MaterialKind::DarkMetal, corner(x0, z0),
                                corner(x1, z0), corner(x1, z1), corner(x0, z1),
                                normal, 0.0f, 0.0f, (x1 - x0) / 1.75f,
                                (z1 - z0) / 1.75f, 0.8f, 1.0f);
            }
        }
        // スロープ両縁の危険表示。
        const bool alongZ = ramp.axis == 0;
        for (int edge = 0; edge < 2; ++edge) {
            const float edgeRate = edge == 0 ? 0.04f : 0.96f;
            const VECTOR from = alongZ
                ? VGet(ramp.minimumX + width * edgeRate,
                       RampHeight(ramp, ramp.minimumX, ramp.minimumZ) + 0.035f,
                       ramp.minimumZ)
                : VGet(ramp.minimumX,
                       RampHeight(ramp, ramp.minimumX, ramp.minimumZ) + 0.035f,
                       ramp.minimumZ + depth * edgeRate);
            const VECTOR to = alongZ
                ? VGet(ramp.minimumX + width * edgeRate,
                       RampHeight(ramp, ramp.maximumX, ramp.maximumZ) + 0.035f,
                       ramp.maximumZ)
                : VGet(ramp.maximumX,
                       RampHeight(ramp, ramp.maximumX, ramp.maximumZ) + 0.035f,
                       ramp.minimumZ + depth * edgeRate);
            AddFlatSegment(context.glow, from, to, 0.09f,
                           ScaleColor(palette.gold, 0.16f),
                           ScaleColor(palette.gold, 0.16f));
        }
    }

    // 境界壁の内側面と足元の危険表示。
    const float halfSize = Arena::kHalfSize;
    AddTexturedPlane(context, MaterialKind::Concrete,
                     VGet(-halfSize, 0.0f, halfSize - 0.02f),
                     VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                     halfSize * 2.0f, kWallHeight, 2.125f);
    AddTexturedPlane(context, MaterialKind::Concrete,
                     VGet(halfSize, 0.0f, -halfSize + 0.02f),
                     VGet(-1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                     halfSize * 2.0f, kWallHeight, 2.125f);
    AddTexturedPlane(context, MaterialKind::Concrete,
                     VGet(halfSize - 0.02f, 0.0f, halfSize),
                     VGet(0.0f, 0.0f, -1.0f), VGet(0.0f, 1.0f, 0.0f),
                     halfSize * 2.0f, kWallHeight, 2.125f);
    AddTexturedPlane(context, MaterialKind::Concrete,
                     VGet(-halfSize + 0.02f, 0.0f, -halfSize),
                     VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 1.0f, 0.0f),
                     halfSize * 2.0f, kWallHeight, 2.125f);
    AddTexturedPlane(context, MaterialKind::Hazard,
                     VGet(-halfSize, 0.14f, halfSize - 0.17f),
                     VGet(1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                     halfSize * 2.0f, 0.36f, 0.72f);
    AddTexturedPlane(context, MaterialKind::Hazard,
                     VGet(halfSize, 0.14f, -halfSize + 0.17f),
                     VGet(-1.0f, 0.0f, 0.0f), VGet(0.0f, 1.0f, 0.0f),
                     halfSize * 2.0f, 0.36f, 0.72f);
    AddTexturedPlane(context, MaterialKind::Hazard,
                     VGet(halfSize - 0.17f, 0.14f, halfSize),
                     VGet(0.0f, 0.0f, -1.0f), VGet(0.0f, 1.0f, 0.0f),
                     halfSize * 2.0f, 0.36f, 0.72f);
    AddTexturedPlane(context, MaterialKind::Hazard,
                     VGet(-halfSize + 0.17f, 0.14f, -halfSize),
                     VGet(0.0f, 0.0f, 1.0f), VGet(0.0f, 1.0f, 0.0f),
                     halfSize * 2.0f, 0.36f, 0.72f);

    // 柱・遮蔽物。面取りの内側に収まる幅で貼り、浮いて見せない。
    for (const Obstacle& obstacle : Obstacles()) {
        const float ground = GroundHeightAt(obstacle.centerX, obstacle.centerZ);
        const VECTOR minimum = VGet(obstacle.centerX - obstacle.halfWidth * 0.82f,
                                    ground, obstacle.centerZ - obstacle.halfDepth * 0.82f);
        const VECTOR maximum = VGet(obstacle.centerX + obstacle.halfWidth * 0.82f,
                                    ground + obstacle.height,
                                    obstacle.centerZ + obstacle.halfDepth * 0.82f);
        AddTexturedBox(context,
                       obstacle.isPillar ? MaterialKind::Concrete
                                         : MaterialKind::RustMetal,
                       MaterialKind::DarkMetal, minimum, maximum, 1.4f);
        AddShadowDisc(context.shadow, obstacle.centerX, ground + 0.035f,
                      obstacle.centerZ,
                      std::max(obstacle.halfWidth, obstacle.halfDepth) *
                          (1.45f + 0.35f * bakedOcclusion),
                      aoAlpha);
    }

    // 固定構造物。
    AddTexturedBox(context, MaterialKind::DarkMetal, MaterialKind::DarkMetal,
                   VGet(-2.55f, 1.2f, 0.45f), VGet(2.55f, 5.4f, 5.55f), 1.7f);
    AddTexturedBox(context, MaterialKind::RustMetal, MaterialKind::DarkMetal,
                   VGet(-1.95f, 5.4f, 1.05f), VGet(1.95f, 7.4f, 4.95f), 1.5f);
    AddTexturedCylinder(context, MaterialKind::RustMetal,
                        VGet(-26.4f, 1.6f, 14.0f), VGet(-26.4f, 5.2f, 14.0f),
                        2.07f);
    AddTexturedPlane(context, MaterialKind::DarkMetal,
                     VGet(-30.9f, 1.75f, 4.8f), VGet(0.0f, 0.0f, 1.0f),
                     VGet(0.0f, 1.0f, 0.0f), 8.4f, 5.0f, 1.4f);
    for (float side : {-1.0f, 1.0f}) {
        AddTexturedBox(context, MaterialKind::Concrete, MaterialKind::Concrete,
                       VGet(side * 6.5f - 1.25f, 0.8f, 29.2f),
                       VGet(side * 6.5f + 1.25f, 7.0f, 33.8f), 1.8f);
        AddTexturedBox(context, MaterialKind::Concrete, MaterialKind::Concrete,
                       VGet(side * 6.2f - 0.62f, 0.45f, -33.0f),
                       VGet(side * 6.2f + 0.62f, 5.6f, -31.8f), 1.4f);
        AddTexturedBox(context, MaterialKind::Concrete, MaterialKind::DarkMetal,
                       VGet(side * 17.0f - 0.45f, 0.0f, 1.95f),
                       VGet(side * 17.0f + 0.45f, 6.4f, 3.25f), 1.4f);
        AddTexturedCylinder(context, MaterialKind::RustMetal,
                            VGet(side * 11.0f, 0.8f, 32.5f),
                            VGet(side * 11.0f, 9.5f, 32.5f), 0.77f);
    }
    AddTexturedFloor(context, MaterialKind::Grate, -17.6f, 17.6f, 1.85f, 3.35f,
                     6.07f, 1.4f, false);
    AddTexturedCylinder(context, MaterialKind::DarkMetal,
                        VGet(-17.6f, 6.45f, 2.05f), VGet(17.6f, 6.45f, 2.05f),
                        0.31f);
    AddTexturedCylinder(context, MaterialKind::RustMetal,
                        VGet(-17.6f, 6.35f, 3.15f), VGet(17.6f, 6.35f, 3.15f),
                        0.23f);
    AddTexturedCylinder(context, MaterialKind::DarkMetal,
                        VGet(-26.4f, 4.6f, 14.0f), VGet(-21.5f, 2.2f, 14.0f),
                        0.25f);
    for (const ContainerSpec& container : kContainerSpecs) {
        AddTexturedBox(context, MaterialKind::RustMetal,
                       MaterialKind::DarkMetal,
                       VGet(container.centerX - container.halfWidth * 0.92f, 0.0f,
                            container.centerZ - container.halfDepth * 0.92f),
                       VGet(container.centerX + container.halfWidth * 0.92f,
                            container.height,
                            container.centerZ + container.halfDepth * 0.92f),
                       1.6f);
        AddShadowDisc(context.shadow, container.centerX, 0.035f,
                      container.centerZ,
                      container.halfWidth * (1.2f + 0.3f * bakedOcclusion),
                      aoAlpha);
    }

    // 壁際と台の足元の暗がり、通路下の影。
    AddShadowQuad(context.shadow, VGet(-halfSize, 0.04f, halfSize),
                  VGet(halfSize, 0.04f, halfSize),
                  VGet(halfSize, 0.04f, halfSize - aoWidth),
                  VGet(-halfSize, 0.04f, halfSize - aoWidth), aoAlpha, 0);
    AddShadowQuad(context.shadow, VGet(halfSize, 0.04f, -halfSize),
                  VGet(-halfSize, 0.04f, -halfSize),
                  VGet(-halfSize, 0.04f, -halfSize + aoWidth),
                  VGet(halfSize, 0.04f, -halfSize + aoWidth), aoAlpha, 0);
    AddShadowQuad(context.shadow, VGet(halfSize, 0.04f, halfSize),
                  VGet(halfSize, 0.04f, -halfSize),
                  VGet(halfSize - aoWidth, 0.04f, -halfSize),
                  VGet(halfSize - aoWidth, 0.04f, halfSize), aoAlpha, 0);
    AddShadowQuad(context.shadow, VGet(-halfSize, 0.04f, -halfSize),
                  VGet(-halfSize, 0.04f, halfSize),
                  VGet(-halfSize + aoWidth, 0.04f, halfSize),
                  VGet(-halfSize + aoWidth, 0.04f, -halfSize), aoAlpha, 0);
    // 内側にもう一段狭く濃い帯と四隅の円盤を重ねる（練習場と同じ形）。
    AddShadowQuad(context.shadow, VGet(-halfSize, 0.042f, halfSize),
                  VGet(halfSize, 0.042f, halfSize),
                  VGet(halfSize, 0.042f, halfSize - aoWidth * 0.45f),
                  VGet(-halfSize, 0.042f, halfSize - aoWidth * 0.45f),
                  aoInnerAlpha, 0);
    AddShadowQuad(context.shadow, VGet(halfSize, 0.042f, -halfSize),
                  VGet(-halfSize, 0.042f, -halfSize),
                  VGet(-halfSize, 0.042f, -halfSize + aoWidth * 0.45f),
                  VGet(halfSize, 0.042f, -halfSize + aoWidth * 0.45f),
                  aoInnerAlpha, 0);
    AddShadowQuad(context.shadow, VGet(halfSize, 0.042f, halfSize),
                  VGet(halfSize, 0.042f, -halfSize),
                  VGet(halfSize - aoWidth * 0.45f, 0.042f, -halfSize),
                  VGet(halfSize - aoWidth * 0.45f, 0.042f, halfSize),
                  aoInnerAlpha, 0);
    AddShadowQuad(context.shadow, VGet(-halfSize, 0.042f, -halfSize),
                  VGet(-halfSize, 0.042f, halfSize),
                  VGet(-halfSize + aoWidth * 0.45f, 0.042f, halfSize),
                  VGet(-halfSize + aoWidth * 0.45f, 0.042f, -halfSize),
                  aoInnerAlpha, 0);
    for (float cornerX : {-halfSize + 0.6f, halfSize - 0.6f}) {
        for (float cornerZ : {-halfSize + 0.6f, halfSize - 0.6f}) {
            AddShadowDisc(context.shadow, cornerX, 0.044f, cornerZ,
                          aoWidth * 1.15f, aoInnerAlpha);
        }
    }
    AddShadowQuad(context.shadow, VGet(20.0f, 0.045f, -18.0f),
                  VGet(31.0f, 0.045f, -18.0f), VGet(31.0f, 0.045f, 18.0f),
                  VGet(20.0f, 0.045f, 18.0f), aoAlpha, aoAlpha);
    AddShadowDisc(context.shadow, 0.0f, 0.04f, 2.0f, 12.5f,
                  static_cast<int>(aoAlpha * 0.55f));

    // 非常灯・端末光・反応炉・炉口の光だまりと、濡れた床の反射の筋。
    const struct {
        float x;
        float z;
        float y;
        float radius;
        COLOR_U8 color;
    } kLightPools[] = {
        {0.0f, 2.0f, 1.26f, 7.5f, palette.magenta},
        {0.0f, 27.0f, 0.86f, 8.0f, MakeColor(255, 82, 24)},
        {-25.0f, 9.0f, 1.66f, 6.0f, palette.cyan},
        {25.5f, 0.0f, 2.46f, 6.5f, palette.cyan},
        {0.0f, -27.0f, 0.06f, 7.0f, palette.magenta},
        {-20.0f, -20.0f, 0.06f, 5.0f, palette.magenta},
        {20.0f, -20.0f, 0.06f, 5.0f, palette.cyan},
        {-20.0f, 24.0f, 0.06f, 5.0f, palette.cyan},
        {20.0f, 24.0f, 0.06f, 5.0f, palette.magenta},
    };
    for (const auto& pool : kLightPools) {
        AddFlatDisc(context.glow, pool.x, pool.y, pool.z, pool.radius,
                    ScaleColor(pool.color, 0.16f * emergency * pulse),
                    MakeColor(0, 0, 0), 28);
        if (wetness > 0.01f) {
            // 光源から中央へ伸びる細い反射。濡れた床らしく見せる。
            const VECTOR from = VGet(pool.x, pool.y + 0.01f, pool.z);
            const VECTOR to = VGet(pool.x * 0.45f, pool.y + 0.01f,
                                   pool.z * 0.45f + 1.0f);
            AddFlatSegment(context.glow, from, to, pool.radius * 0.16f,
                           ScaleColor(pool.color, 0.20f * wetness * emergency),
                           MakeColor(0, 0, 0));
            // 芯の細い反射を重ね、濡れた床の鏡面らしい筋にする。
            AddFlatSegment(context.glow, from, to, pool.radius * 0.05f,
                           ScaleColor(pool.color, 0.34f * wetness * emergency),
                           MakeColor(0, 0, 0));
            AddFlatDisc(context.glow, pool.x, pool.y + 0.012f, pool.z,
                        pool.radius * 0.35f,
                        ScaleColor(pool.color, 0.10f * wetness * emergency),
                        MakeColor(0, 0, 0), 24);
        }
    }
    // 油だまり。暗い円盤に端末光の縁を添える。
    for (int i = 0; i < 14; ++i) {
        const std::uint32_t seed = 31000u + static_cast<std::uint32_t>(i) * 47u;
        const float x = HashRange(seed, -30.0f, 30.0f);
        const float z = HashRange(seed + 1u, -30.0f, 30.0f);
        if (GroundHeightAt(x, z) > 0.05f) {
            continue;
        }
        const float radius = HashRange(seed + 2u, 0.9f, 2.0f);
        AddShadowDisc(context.shadow, x, 0.038f, z, radius,
                      static_cast<int>(120.0f * (0.4f + 0.6f * wetness)));
        AddFlatRing(context.glow, x, 0.042f, z, radius * 0.82f, radius,
                    ScaleColor(palette.cyan, 0.05f * wetness),
                    MakeColor(0, 0, 0), 24);
    }
}

/// @brief 材質バッファを分割して描く。失敗した材質は描かず頂点色へ戻す。
void DrawMaterialSurfaces(
    std::array<std::vector<VERTEX3D>, kMaterialCount>& surfaces,
    float reliefScale, int textureSize, float roughnessVariation)
{
    const std::array<int, kMaterialCount>& textures =
        MaterialTextures(reliefScale, textureSize, roughnessVariation);
    constexpr std::size_t kMaxTrianglesPerDraw = 4096;
    for (int material = 0; material < kMaterialCount; ++material) {
        const int handle = textures[static_cast<std::size_t>(material)];
        if (handle == -1) {
            continue;
        }
        std::vector<VERTEX3D>& geometry =
            surfaces[static_cast<std::size_t>(material)];
        for (std::size_t offset = 0; offset < geometry.size();
             offset += kMaxTrianglesPerDraw * 3) {
            const std::size_t chunkVertices =
                std::min(geometry.size() - offset, kMaxTrianglesPerDraw * 3);
            DrawPolygon3D(geometry.data() + offset,
                          static_cast<int>(chunkVertices / 3), handle, FALSE);
        }
    }
}

/// @brief 頂点バッファを安全な大きさへ分けて描く。
/// @details 大量のポリゴンを1回で送ると、DxLibの内部バッファ上限を超えて
///          そのバッファ全体が描かれないことがある。ステージだけが消えて
///          UIとモデルが残る症状の再発防止として、必ず分割して送る。
void DrawGeometry(std::vector<VERTEX3D>& geometry)
{
    constexpr std::size_t kMaxTrianglesPerDraw = 4096;
    for (std::size_t offset = 0; offset < geometry.size();
         offset += kMaxTrianglesPerDraw * 3) {
        const std::size_t remaining = geometry.size() - offset;
        const std::size_t chunkVertices =
            std::min(remaining, kMaxTrianglesPerDraw * 3);
        if (SceneLighting::IsInSoftShadowDepthPass()) {
            // ソフトシャドウの深度パスでは、色ではなく光源からの
            // 深度を書くシェーダーで同じ三角形を描く。
            SceneLighting::DrawSoftShadowCasterGeometry(
                geometry.data() + offset,
                static_cast<int>(chunkVertices / 3));
        } else if (SceneLighting::IsInVolumetricDepthPass()) {
            // ボリュメトリックの深度パスでは、カメラからの実距離を
            // 書くシェーダーで同じ三角形を描く。
            SceneLighting::DrawVolumetricCasterGeometry(
                geometry.data() + offset,
                static_cast<int>(chunkVertices / 3));
        } else {
            DrawPolygon3D(geometry.data() + offset,
                          static_cast<int>(chunkVertices / 3),
                          DX_NONE_GRAPH, FALSE);
        }
    }
}

/// @brief 床面（y=0付近の水平面）の三角形か。
/// @details 平面反射の対象と、反射描画から除く対象の判定に使う。
///          材質面の床は0.012〜0.032mだけ浮かせてあるため、
///          その範囲を含める。台の上面（0.4m以上）は含めない。
bool IsFloorTriangle(const VERTEX3D& vertex0, const VERTEX3D& vertex1,
                     const VERTEX3D& vertex2)
{
    const float maximumY =
        std::max({vertex0.pos.y, vertex1.pos.y, vertex2.pos.y});
    const float minimumY =
        std::min({vertex0.pos.y, vertex1.pos.y, vertex2.pos.y});
    return maximumY <= 0.06f && minimumY >= -0.05f &&
           vertex0.norm.y > 0.9f && vertex1.norm.y > 0.9f &&
           vertex2.norm.y > 0.9f;
}

/// @brief 床面の三角形だけ、または床面以外の三角形だけを集める。
void CollectTriangles(const std::vector<VERTEX3D>& source,
                      bool collectFloor,
                      std::vector<VERTEX3D>& destination)
{
    destination.clear();
    for (size_t offset = 0; offset + 2 < source.size(); offset += 3) {
        const bool isFloor = IsFloorTriangle(
            source[offset], source[offset + 1], source[offset + 2]);
        if (isFloor == collectFloor) {
            destination.push_back(source[offset]);
            destination.push_back(source[offset + 1]);
            destination.push_back(source[offset + 2]);
        }
    }
}

/// @brief 床面を除いて頂点列を描く。反射描画用。
void DrawGeometryWithoutFloor(std::vector<VERTEX3D>& geometry)
{
    static std::vector<VERTEX3D> filtered;
    CollectTriangles(geometry, false, filtered);
    DrawGeometry(filtered);
}

/// @brief 床面を除いて材質面を描く。反射描画用。
void DrawMaterialSurfacesWithoutFloor(
    std::array<std::vector<VERTEX3D>, kMaterialCount>& surfaces,
    float reliefScale, int textureSize, float roughnessVariation)
{
    const std::array<int, kMaterialCount>& textures =
        MaterialTextures(reliefScale, textureSize, roughnessVariation);
    static std::vector<VERTEX3D> filtered;
    for (int material = 0; material < kMaterialCount; ++material) {
        const int handle = textures[static_cast<size_t>(material)];
        if (handle == -1) {
            continue;
        }
        CollectTriangles(surfaces[static_cast<size_t>(material)],
                         false, filtered);
        constexpr std::size_t kMaxTrianglesPerDraw = 4096;
        for (std::size_t offset = 0; offset < filtered.size();
             offset += kMaxTrianglesPerDraw * 3) {
            const std::size_t chunkVertices =
                std::min(filtered.size() - offset,
                         kMaxTrianglesPerDraw * 3);
            DrawPolygon3D(filtered.data() + offset,
                          static_cast<int>(chunkVertices / 3), handle,
                          FALSE);
        }
    }
}

/// @brief 材質ごとの反射の強さと粗さ。床と金属で分ける。
struct ReflectionMaterialRate {
    float floorStrength;
    float floorRoughness;
    float metalStrength;
    float metalRoughness;
};

ReflectionMaterialRate ReflectionRateFor(MaterialKind kind)
{
    switch (kind) {
    case MaterialKind::Concrete:
        // 濡れたコンクリートは弱く、大きくぼけて映る。
        return {0.35f, 1.6f, 0.0f, 1.0f};
    case MaterialKind::FloorPlate:
        return {1.0f, 0.8f, 0.7f, 0.9f};
    case MaterialKind::RustMetal:
        return {0.45f, 1.4f, 0.5f, 1.4f};
    case MaterialKind::DarkMetal:
        return {1.0f, 0.6f, 0.9f, 0.7f};
    case MaterialKind::Grate:
        return {0.6f, 1.1f, 0.6f, 1.1f};
    case MaterialKind::Hazard:
    case MaterialKind::Count:
        return {0.0f, 1.0f, 0.0f, 1.0f};
    }
    return {0.0f, 1.0f, 0.0f, 1.0f};
}

/// @brief 床の平面反射と金属の環境反射を材質面へ重ねる。
/// @details 床面は投影サンプリングの平面反射、床以外の金属面
///          （台の上面・設備・配管等）は法線と視線の反射方向で
///          読む環境反射にする。材質面が無い場合（テクスチャ無効時）
///          は不透明面の床へ平面反射を重ねる。
void DrawReflectionOverlays(
    std::array<std::vector<VERTEX3D>, kMaterialCount>& surfaces,
    std::vector<VERTEX3D>& opaqueGeometry)
{
    if (!SceneLighting::IsReflectionReady()) {
        return;
    }
    static std::vector<VERTEX3D> filtered;
    bool hasMaterialSurface = false;
    for (int material = 0; material < kMaterialCount; ++material) {
        const MaterialKind kind = static_cast<MaterialKind>(material);
        const ReflectionMaterialRate rate = ReflectionRateFor(kind);
        std::vector<VERTEX3D>& geometry =
            surfaces[static_cast<size_t>(material)];
        if (!geometry.empty()) {
            hasMaterialSurface = true;
        }
        if (rate.floorStrength > 0.0f) {
            CollectTriangles(geometry, true, filtered);
            SceneLighting::DrawReflectionOverlayGeometry(
                filtered.data(),
                static_cast<int>(filtered.size() / 3), false,
                rate.floorStrength, rate.floorRoughness);
        }
        if (rate.metalStrength > 0.0f) {
            CollectTriangles(geometry, false, filtered);
            SceneLighting::DrawReflectionOverlayGeometry(
                filtered.data(),
                static_cast<int>(filtered.size() / 3), true,
                rate.metalStrength, rate.metalRoughness);
        }
    }
    if (!hasMaterialSurface) {
        CollectTriangles(opaqueGeometry, true, filtered);
        SceneLighting::DrawReflectionOverlayGeometry(
            filtered.data(), static_cast<int>(filtered.size() / 3),
            false, 0.7f, 1.0f);
    }
}

} // namespace

namespace Arena {

void SetTuningConfig(const TuningConfig* tuningConfig)
{
    g_tuningConfig = tuningConfig;
}

void SetStageLayout(StageLayout layout)
{
    g_stageLayout = layout;
}

StageLayout GetStageLayout()
{
    return g_stageLayout;
}

float ActiveHalfSize()
{
    return ActiveHalfSizeInternal();
}

float GroundHeight(float x, float z)
{
    return GroundHeightAt(x, z);
}

float SupportHeight(float x, float z, float referenceY)
{
    return SupportHeightAt(x, z, referenceY);
}

GroundMaterial GroundMaterialAt(float x, float z, float referenceY)
{
    if (IsTutorialYard()) {
        (void)referenceY;
        // 描画側の区画と合わせる。中央レーンは鋼板、壁際は格子、
        // その間はコンクリートで、足音振動でも場所が分かる。
        const float halfSize = TutorialHalfSize();
        if (std::abs(x) > halfSize - 1.6f) {
            return GroundMaterial::Grate;
        }
        if (std::abs(x) < 6.0f) {
            return GroundMaterial::MetalPlate;
        }
        return GroundMaterial::Concrete;
    }
    const float support = SupportHeightAt(x, z, referenceY);
    // スロープ上は材質より傾斜の感触を優先する。
    for (const Ramp& ramp : kRamps) {
        if (IsInRamp(x, z, ramp) &&
            std::abs(support - RampHeight(ramp, x, z)) < 0.05f) {
            return GroundMaterial::Slope;
        }
    }
    // 配管橋の床はグレーチング。
    if (IsInsideRect(x, z, -14.0f, 14.0f, 1.85f, 3.35f) && support > 5.0f) {
        return GroundMaterial::Grate;
    }
    // 台の上面。描画側の床材質の区画と合わせる。
    if (IsOnCentralDais(x, z) && support > 0.6f) {
        return GroundMaterial::DarkMetal;
    }
    if (IsInsideRect(x, z, 20.0f, 31.0f, -18.0f, 18.0f) && support > 1.8f) {
        return GroundMaterial::Grate; // 東整備通路
    }
    if (IsInsideRect(x, z, -31.0f, -21.0f, -2.0f, 20.0f) && support > 1.0f) {
        return GroundMaterial::RustMetal; // 西搬入ドック
    }
    if (IsInsideRect(x, z, -18.0f, 18.0f, 24.0f, 34.0f) && support > 0.4f) {
        return GroundMaterial::Concrete; // 北炉前広場
    }
    if (IsInsideRect(x, z, -12.0f, 12.0f, -34.0f, -28.0f) && support > 0.2f) {
        return GroundMaterial::MetalPlate; // 南搬入口の段
    }
    // 地面。西の排水帯は格子、その西側はコンクリート、他は鋼板。
    if (IsInsideRect(x, z, -17.8f, -12.2f, -23.5f, 23.5f)) {
        return GroundMaterial::Grate;
    }
    if (x < -18.0f) {
        return GroundMaterial::Concrete;
    }
    return GroundMaterial::MetalPlate;
}

void DrawShadowCasters(const VECTOR& focusPosition, float areaSize)
{
    if (g_shadowCasterGeometry.empty()) {
        return;
    }
    const float halfArea = std::clamp(areaSize, 16.0f, 90.0f) * 0.5f;
    const float activeHalfSize = ActiveHalfSizeInternal();
    const float centerX =
        std::clamp(focusPosition.x, -activeHalfSize, activeHalfSize);
    const float centerZ =
        std::clamp(focusPosition.z, -activeHalfSize, activeHalfSize);
    // 範囲外と遠景ビルの三角形は影へ送らず、描画量を抑える。
    static std::vector<VERTEX3D> casters;
    casters.clear();
    if (casters.capacity() < g_shadowCasterGeometry.size()) {
        casters.reserve(g_shadowCasterGeometry.size());
    }
    for (size_t offset = 0; offset + 2 < g_shadowCasterGeometry.size();
         offset += 3) {
        const VECTOR& position0 = g_shadowCasterGeometry[offset].pos;
        const VECTOR& position1 = g_shadowCasterGeometry[offset + 1].pos;
        const VECTOR& position2 = g_shadowCasterGeometry[offset + 2].pos;
        const float centroidX = (position0.x + position1.x + position2.x) / 3.0f;
        const float centroidZ = (position0.z + position1.z + position2.z) / 3.0f;
        const float centroidY = (position0.y + position1.y + position2.y) / 3.0f;
        if (std::abs(centroidX - centerX) > halfArea ||
            std::abs(centroidZ - centerZ) > halfArea || centroidY > 26.0f) {
            continue;
        }
        casters.push_back(g_shadowCasterGeometry[offset]);
        casters.push_back(g_shadowCasterGeometry[offset + 1]);
        casters.push_back(g_shadowCasterGeometry[offset + 2]);
    }
    SetUseBackCulling(FALSE);
    DrawGeometry(casters);
    SetUseBackCulling(TRUE);
}

void Draw(float elapsedSeconds)
{
    // 毎フレームの確保を避けるため、用途別のジオメトリ用バッファを使い回す。
    // 反射パスでも前フレーム分を使うため、バッファはファイル側で持つ。
    std::vector<VERTEX3D>& skyGeometry = g_skyGeometry;
    std::vector<VERTEX3D>& skyGlowGeometry = g_skyGlowGeometry;
    std::vector<VERTEX3D>& opaqueGeometry = g_shadowCasterGeometry;
    std::vector<VERTEX3D>& glowGeometry = g_glowGeometry;
    std::array<std::vector<VERTEX3D>, kMaterialCount>& materialGeometry =
        g_materialGeometry;
    std::vector<VERTEX3D>& shadowGeometry = g_arenaShadowGeometry;
    skyGeometry.clear();
    skyGlowGeometry.clear();
    opaqueGeometry.clear();
    glowGeometry.clear();
    for (std::vector<VERTEX3D>& geometry : materialGeometry) {
        geometry.clear();
        if (geometry.capacity() < 16384) {
            geometry.reserve(16384);
        }
    }
    shadowGeometry.clear();
    if (shadowGeometry.capacity() < 8192) {
        shadowGeometry.reserve(8192);
    }
    if (skyGeometry.capacity() < 4096) {
        skyGeometry.reserve(4096);
    }
    if (skyGlowGeometry.capacity() < 4096) {
        skyGlowGeometry.reserve(4096);
    }
    if (opaqueGeometry.capacity() < 131072) {
        opaqueGeometry.reserve(131072);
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
    if (IsTutorialYard()) {
        BuildTutorialYard(elapsedSeconds, palette, opaqueGeometry,
                          glowGeometry);
        BuildBoundary(elapsedSeconds, palette, opaqueGeometry, glowGeometry,
                      TutorialHalfSize());
    } else {
        BuildLevel(elapsedSeconds, palette, opaqueGeometry, glowGeometry);
        BuildBoundary(elapsedSeconds, palette, opaqueGeometry, glowGeometry,
                      kHalfSize);
        BuildObstacles(elapsedSeconds, palette, opaqueGeometry,
                       glowGeometry);
    }
    BuildSkyline(elapsedSeconds, palette, opaqueGeometry, glowGeometry);
    BuildAtmosphere(elapsedSeconds, palette, glowGeometry);
    {
        // テクスチャ無効時も、影と光だまりだけは組み立てる。
        MaterialContext materialContext{palette, tuning, elapsedSeconds,
                                        materialGeometry, shadowGeometry,
                                        glowGeometry};
        BuildMaterialSurfaces(materialContext);
    }

    SetUseBackCulling(FALSE);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetDrawBright(255, 255, 255);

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
    // ボリュメトリックが使えるフレームでは、指数霧の透過率が距離の
    // 減衰を担うため従来の距離霧を切り、二重に霧を掛けない。
    // 反射テクスチャ側は従来どおり距離霧で遠景を沈める。
    SetFogEnable(SceneLighting::IsVolumetricReady() ? FALSE : TRUE);
    SetFogColor(arenaTuning.fogColor.red, arenaTuning.fogColor.green,
                arenaTuning.fogColor.blue);
    SetFogStartEnd(arenaTuning.fogStart, arenaTuning.fogEnd);
    // 不透明面と材質面だけライティングと影を受ける。空・発光・光だまりは
    // 頂点色のまま描き、二重に暗くならないようにする。
    SceneLighting::SetReceiverEnabled(true);
    DrawGeometry(opaqueGeometry);

    // 材質面は頂点色の上へ薄く重ね、濃さで質感を調整する。
    // 生成に失敗した場合は何も描かず、従来の頂点色描画のままになる。
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 255);
    DrawMaterialSurfaces(materialGeometry,
                            arenaTuning.materialReliefStrength,
                            arenaTuning.materialTextureSize,
                            arenaTuning.roughnessVariationStrength);
    // ソフトシャドウは材質面まで描いた上へ乗算で重ねる。
    // 不透明面と同じ形を1回だけ重ね、材質面と二重に暗くしない。
    SceneLighting::DrawSoftShadowOverlayGeometry(
        opaqueGeometry.data(),
        static_cast<int>(opaqueGeometry.size() / 3));
    // 床の平面反射と金属の環境反射を重ねる。暗がりと光だまりは
    // この後で描くため、反射の上へ接地感と発光が残る。
    DrawReflectionOverlays(materialGeometry, opaqueGeometry);
    SceneLighting::SetReceiverEnabled(false);
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 255);
    SetFogEnable(SceneLighting::IsVolumetricReady() ? FALSE : TRUE);
    SetWriteZBuffer3D(FALSE);
    DrawGeometry(shadowGeometry);
    SetWriteZBuffer3D(TRUE);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);

    SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
    SetWriteZBuffer3D(FALSE);
    DrawGeometry(glowGeometry);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetWriteZBuffer3D(TRUE);
    SetUseZBuffer3D(TRUE);
    SetFogEnable(FALSE);
    SetDrawBright(255, 255, 255);
    SetUseBackCulling(TRUE);
}

void DrawReflection()
{
    // 前フレームの形状が無い初回は、背景色だけの反射になる。
    if (g_shadowCasterGeometry.empty() && g_skyGeometry.empty()) {
        return;
    }
    const TuningValues defaults;
    const TuningValues& tuning =
        g_tuningConfig != nullptr ? g_tuningConfig->GetValues() : defaults;
    const ArenaTuning& arenaTuning = tuning.arena;

    SetUseBackCulling(FALSE);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetDrawBright(255, 255, 255);

    // 空とその発光。床の下から見るため、空の下半分も映る。
    SetFogEnable(FALSE);
    DrawGeometry(g_skyGeometry);
    SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
    SetWriteZBuffer3D(FALSE);
    DrawGeometry(g_skyGlowGeometry);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetWriteZBuffer3D(TRUE);

    SetFogEnable(TRUE);
    SetFogColor(arenaTuning.fogColor.red, arenaTuning.fogColor.green,
                arenaTuning.fogColor.blue);
    SetFogStartEnd(arenaTuning.fogStart, arenaTuning.fogEnd);
    // 床面そのものは除く。床の下から見ると視界を塞ぎ、反射へ
    // 映る物が見えなくなるためである。台や設備の上面は残す。
    SceneLighting::SetReceiverEnabled(true);
    DrawGeometryWithoutFloor(g_shadowCasterGeometry);
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 255);
    DrawMaterialSurfacesWithoutFloor(
        g_materialGeometry, arenaTuning.materialReliefStrength,
        arenaTuning.materialTextureSize,
        arenaTuning.roughnessVariationStrength);
    SceneLighting::SetReceiverEnabled(false);
    // ネオン等の発光は反射へ映す。床の光だまりは床面判定で除かれる。
    SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
    SetWriteZBuffer3D(FALSE);
    DrawGeometryWithoutFloor(g_glowGeometry);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetWriteZBuffer3D(TRUE);
    SetUseZBuffer3D(TRUE);
    SetFogEnable(FALSE);
    SetDrawBright(255, 255, 255);
    SetUseBackCulling(TRUE);
}

void DrawVolumetricDepth()
{
    // 前フレームの形状が無い初回は、深度が最遠のままになる。
    if (g_shadowCasterGeometry.empty()) {
        return;
    }
    SetUseBackCulling(FALSE);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetFogEnable(FALSE);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    // 不透明形状だけを深度へ描く。空・発光・光だまり・暗がりは
    // 霧の手前にある物ではないため含めない。床も含めることで、
    // 床面でレイが止まり、床下へ霧が積もらない。
    DrawGeometry(g_shadowCasterGeometry);
    SetUseBackCulling(TRUE);
}

void DrawContactShadow(const VECTOR& position, float radius)
{
    const TuningValues defaults;
    const TuningValues& tuning =
        g_tuningConfig != nullptr ? g_tuningConfig->GetValues() : defaults;
    // 実影が出ている間は接地影を弱め、二重の影で足元が潰れないようにする。
    const float strength = tuning.lights.contactShadowStrength *
                           (SceneLighting::IsShadowActive() ? 0.45f : 1.0f);
    if (strength <= 0.01f || radius <= 0.0f) {
        return;
    }
    const float ground =
        SupportHeightAt(position.x, position.z, position.y);
    const float heightAboveGround = std::max(position.y - ground, 0.0f);
    // 高く跳ぶほど影は薄く広がる。打ち上げ中も位置が読み取れる。
    const float spread = radius * (1.0f + heightAboveGround * 0.16f);
    const int alpha = static_cast<int>(
        150.0f * strength / (1.0f + heightAboveGround * 0.45f));
    static std::vector<VERTEX3D> shadow;
    shadow.clear();
    AddShadowDisc(shadow, position.x, ground + 0.05f, position.z, spread,
                  alpha);
    SetUseBackCulling(FALSE);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(FALSE);
    SetFogEnable(TRUE);
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 255);
    DrawGeometry(shadow);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetWriteZBuffer3D(TRUE);
    SetFogEnable(FALSE);
    SetUseBackCulling(TRUE);
}

void ResolveCollision(VECTOR& position, float radius)
{
    const float limit = ActiveHalfSizeInternal() - radius;
    position.x = std::clamp(position.x, -limit, limit);
    position.z = std::clamp(position.z, -limit, limit);

    if (IsTutorialYard()) {
        // 練習場の判定は境界壁と隅・入口の標識柱だけ。中央レーンと
        // 的のまわりには、体が引っ掛かる形を置かない。
        if (position.y < kTutorialPostHeight - 0.25f) {
            for (const TutorialPost& post : TutorialPosts()) {
                PushOutOfRect(position, radius,
                              post.centerX - kTutorialPostHalfSize,
                              post.centerX + kTutorialPostHalfSize,
                              post.centerZ - kTutorialPostHalfSize,
                              post.centerZ + kTutorialPostHalfSize);
            }
        }
        return;
    }

    // 固定構造物。手すりや配管橋のように高い位置にあるものは、
    // その高さに体が届くときだけ塞ぐ（通路の下は通れる）。
    for (const FixedObstacle& obstacle : kFixedObstacles) {
        if (position.y >= obstacle.topY - 0.25f ||
            position.y + 1.7f <= obstacle.baseY) {
            continue;
        }
        PushOutOfRect(position, radius, obstacle.minimumX, obstacle.maximumX,
                      obstacle.minimumZ, obstacle.maximumZ);
    }

    // 台の側面。上面近くまで上がっていれば乗り移れる。
    for (const Platform& platform : kPlatforms) {
        if (platform.isSolid) {
            if (position.y < platform.height - 0.35f) {
                PushOutOfRect(position, radius, platform.minimumX,
                              platform.maximumX, platform.minimumZ,
                              platform.maximumZ);
            }
        } else if (position.y > platform.height - 2.05f &&
                   position.y < platform.height - 0.35f) {
            // デッキの下は通れるが、跳んで側面へ入ることはできない。
            PushOutOfRect(position, radius, platform.minimumX,
                          platform.maximumX, platform.minimumZ,
                          platform.maximumZ);
        }
    }

    // スロープの側面。登り方向の面は足場だが、横と裏は固体として塞ぐ。
    // 上面近くまで上がっていれば乗り移れるため、上面にいる移動や
    // スロープ上からの落下は妨げない。低い入口付近は段差として登れる。
    for (const Ramp& ramp : kRamps) {
        if (position.x < ramp.minimumX - radius ||
            position.x > ramp.maximumX + radius ||
            position.z < ramp.minimumZ - radius ||
            position.z > ramp.maximumZ + radius) {
            continue;
        }
        const float clampedX =
            std::clamp(position.x, ramp.minimumX, ramp.maximumX);
        const float clampedZ =
            std::clamp(position.z, ramp.minimumZ, ramp.maximumZ);
        const float surfaceHeight = RampHeight(ramp, clampedX, clampedZ);
        if (surfaceHeight <= 0.35f ||
            position.y >= surfaceHeight - 0.35f) {
            continue;
        }
        if (ramp.axis == 0) {
            // Z方向へ登るスロープは、X方向の両側面から押し出す。
            const float pushLeft = position.x - (ramp.minimumX - radius);
            const float pushRight = (ramp.maximumX + radius) - position.x;
            position.x = pushLeft < pushRight ? ramp.minimumX - radius
                                              : ramp.maximumX + radius;
        } else {
            // X方向へ登るスロープは、Z方向の両側面から押し出す。
            const float pushBack = position.z - (ramp.minimumZ - radius);
            const float pushForward = (ramp.maximumZ + radius) - position.z;
            position.z = pushBack < pushForward ? ramp.minimumZ - radius
                                                : ramp.maximumZ + radius;
        }
    }

    for (const Obstacle& obstacle : Obstacles()) {
        // 低い遮蔽物は跳び越えている間だけ通り抜けられる。
        if (position.y >= obstacle.height - 0.25f) {
            continue;
        }
        PushOutOfRect(position, radius,
                      obstacle.centerX - obstacle.halfWidth,
                      obstacle.centerX + obstacle.halfWidth,
                      obstacle.centerZ - obstacle.halfDepth,
                      obstacle.centerZ + obstacle.halfDepth);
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

    if (IsTutorialYard()) {
        // 練習場の射線は標識柱と境界壁だけを止める。本編の反応炉や
        // 台の判定が、見えない壁として的の前に残らないようにする。
        for (const TutorialPost& post : TutorialPosts()) {
            consider(RayBoxDistance(
                origin, direction,
                VGet(post.centerX - kTutorialPostHalfSize, 0.0f,
                     post.centerZ - kTutorialPostHalfSize),
                VGet(post.centerX + kTutorialPostHalfSize,
                     kTutorialPostHeight,
                     post.centerZ + kTutorialPostHalfSize)));
        }
        const float halfSize = TutorialHalfSize();
        const float wallOuter = halfSize + kWallThickness;
        consider(RayBoxDistance(origin, direction,
                                VGet(-wallOuter, 0.0f, halfSize),
                                VGet(wallOuter, kWallHeight, wallOuter)));
        consider(RayBoxDistance(origin, direction,
                                VGet(-wallOuter, 0.0f, -wallOuter),
                                VGet(wallOuter, kWallHeight, -halfSize)));
        consider(RayBoxDistance(origin, direction,
                                VGet(halfSize, 0.0f, -halfSize),
                                VGet(wallOuter, kWallHeight, halfSize)));
        consider(RayBoxDistance(origin, direction,
                                VGet(-wallOuter, 0.0f, -halfSize),
                                VGet(-halfSize, kWallHeight, halfSize)));
        return bestDistance;
    }

    for (const Obstacle& obstacle : Obstacles()) {
        consider(RayBoxDistance(
            origin, direction,
            VGet(obstacle.centerX - obstacle.halfWidth, 0.0f,
                 obstacle.centerZ - obstacle.halfDepth),
            VGet(obstacle.centerX + obstacle.halfWidth, obstacle.height,
                 obstacle.centerZ + obstacle.halfDepth)));
    }
    for (const FixedObstacle& obstacle : kFixedObstacles) {
        consider(RayBoxDistance(
            origin, direction,
            VGet(obstacle.minimumX, obstacle.baseY, obstacle.minimumZ),
            VGet(obstacle.maximumX, obstacle.topY, obstacle.maximumZ)));
    }
    for (const Platform& platform : kPlatforms) {
        const float baseY = platform.isSolid ? 0.0f : platform.height - 0.28f;
        // 中央基壇は角を落とした形なので、射線の箱も少し内側へ寄せる。
        const float inset = (&platform == &kPlatforms[0]) ? 0.6f : 0.0f;
        consider(RayBoxDistance(
            origin, direction,
            VGet(platform.minimumX + inset, baseY, platform.minimumZ + inset),
            VGet(platform.maximumX - inset, platform.height,
                 platform.maximumZ - inset)));
    }
    // スロープは段状に近似して射線を止める。
    for (const Ramp& ramp : kRamps) {
        constexpr int kSteps = 6;
        for (int step = 0; step < kSteps; ++step) {
            const float rate0 = static_cast<float>(step) / kSteps;
            const float rate1 = static_cast<float>(step + 1) / kSteps;
            float minimumX = ramp.minimumX;
            float maximumX = ramp.maximumX;
            float minimumZ = ramp.minimumZ;
            float maximumZ = ramp.maximumZ;
            if (ramp.axis == 0) {
                minimumZ = ramp.minimumZ +
                           (ramp.maximumZ - ramp.minimumZ) * rate0;
                maximumZ = ramp.minimumZ +
                           (ramp.maximumZ - ramp.minimumZ) * rate1;
            } else {
                minimumX = ramp.minimumX +
                           (ramp.maximumX - ramp.minimumX) * rate0;
                maximumX = ramp.minimumX +
                           (ramp.maximumX - ramp.minimumX) * rate1;
            }
            const float topY = std::max(
                RampHeight(ramp, minimumX, minimumZ),
                RampHeight(ramp, maximumX, maximumZ));
            if (topY <= 0.02f) {
                continue;
            }
            consider(RayBoxDistance(origin, direction,
                                    VGet(minimumX, 0.0f, minimumZ),
                                    VGet(maximumX, topY, maximumZ)));
        }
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

float CameraRaycastDistance(const VECTOR& origin, const VECTOR& direction,
                            float maxDistance, float clearance)
{
    const float expand = std::clamp(clearance, 0.0f, 1.0f);
    float bestDistance = -1.0f;
    const auto consider = [&bestDistance, maxDistance](float distance) {
        if (distance >= 0.0f && distance <= maxDistance &&
            (bestDistance < 0.0f || distance < bestDistance)) {
            bestDistance = distance;
        }
    };
    // 判定形状を水平方向へ膨らませ、カメラを点ではなく小さな球として
    // 扱う。角をかすめたときに許容距離が急に切り替わりにくくなる。
    const auto considerBox = [&](const VECTOR& minimum,
                                 const VECTOR& maximum) {
        const VECTOR expandedMinimum =
            VGet(minimum.x - expand, minimum.y - expand * 0.5f,
                 minimum.z - expand);
        const VECTOR expandedMaximum =
            VGet(maximum.x + expand, maximum.y + expand * 0.5f,
                 maximum.z + expand);
        // ピボットが既に膨らませた形状の内側にある場合は、その形状を
        // 無視する。壁に張り付いた状態で距離が0付近へ潰れ、カメラが
        // プレイヤーへ吸い付いて跳ねるのを避けるためである。
        if (origin.x > expandedMinimum.x &&
            origin.x < expandedMaximum.x &&
            origin.y > expandedMinimum.y &&
            origin.y < expandedMaximum.y &&
            origin.z > expandedMinimum.z &&
            origin.z < expandedMaximum.z) {
            return;
        }
        consider(RayBoxDistance(origin, direction, expandedMinimum,
                                expandedMaximum));
    };

    // 練習場では標識柱もカメラ判定へ入れず、境界壁だけを見る。
    // 隅の柱の角でカメラ距離が跳ぶ余地を残さないためである。
    for (const Obstacle& obstacle : Obstacles()) {
        // 柱は常に判定する。低い遮蔽物は、ピボットがその上端より
        // 上にある間は見通しを塞がないため判定から外す。遮蔽物の
        // 上端をかすめるレイで距離が跳ぶのが引っ掛かりの原因だった。
        if (!obstacle.isPillar && origin.y >= obstacle.height + 0.1f) {
            continue;
        }
        considerBox(
            VGet(obstacle.centerX - obstacle.halfWidth, 0.0f,
                 obstacle.centerZ - obstacle.halfDepth),
            VGet(obstacle.centerX + obstacle.halfWidth, obstacle.height,
                 obstacle.centerZ + obstacle.halfDepth));
    }
    for (const FixedObstacle& obstacle : kFixedObstacles) {
        if (IsTutorialYard()) {
            break; // 本編の固定構造物は練習場に無い。
        }
        // 手すりや網足場の側面のような薄い形状はカメラ判定から外す。
        // 薄い板の縁でレイが当たったり外れたりして距離が跳ぶためで、
        // 見た目の遮蔽はシルエット表示側で守る。
        const float thicknessX = obstacle.maximumX - obstacle.minimumX;
        const float thicknessZ = obstacle.maximumZ - obstacle.minimumZ;
        if (std::min(thicknessX, thicknessZ) < 0.45f) {
            continue;
        }
        considerBox(VGet(obstacle.minimumX, obstacle.baseY,
                         obstacle.minimumZ),
                    VGet(obstacle.maximumX, obstacle.topY,
                         obstacle.maximumZ));
    }
    for (const Platform& platform : kPlatforms) {
        if (IsTutorialYard()) {
            break; // 練習場は平坦で、台の側面が無い。
        }
        // 下を通れるデッキと、ピボットより低い台は判定から外す。
        // 台の上面は地面高さ側の押し上げで守り、側面の縁で
        // カメラ距離を跳ばせない。スロープも同じ理由で外す。
        if (!platform.isSolid || origin.y >= platform.height - 0.05f) {
            continue;
        }
        const float inset = (&platform == &kPlatforms[0]) ? 0.6f : 0.0f;
        considerBox(
            VGet(platform.minimumX + inset, 0.0f,
                 platform.minimumZ + inset),
            VGet(platform.maximumX - inset, platform.height,
                 platform.maximumZ - inset));
    }
    // 境界壁は箱ではなく内側の平面として判定する。壁に張り付いた
    // 状態でも距離が連続に決まり、壁の内側へ終わらない。
    const float limit = ActiveHalfSizeInternal() - expand;
    if (direction.x > 1.0e-6f) {
        consider((limit - origin.x) / direction.x);
    } else if (direction.x < -1.0e-6f) {
        consider((-limit - origin.x) / direction.x);
    }
    if (direction.z > 1.0e-6f) {
        consider((limit - origin.z) / direction.z);
    } else if (direction.z < -1.0e-6f) {
        consider((-limit - origin.z) / direction.z);
    }
    return bestDistance;
}

bool IsPositionBlocked(float x, float z, float margin)
{
    return IsPositionBlockedAtHeight(x, z, margin, GroundHeightAt(x, z));
}

bool IsPositionBlockedAtHeight(float x, float z, float margin,
                               float ground)
{
    if (IsTutorialYard()) {
        const float halfSize = TutorialHalfSize();
        if (std::abs(x) > halfSize - margin ||
            std::abs(z) > halfSize - margin) {
            return true;
        }
        if (ground < kTutorialPostHeight - 0.6f) {
            for (const TutorialPost& post : TutorialPosts()) {
                if (std::abs(x - post.centerX) <=
                        kTutorialPostHalfSize + margin &&
                    std::abs(z - post.centerZ) <=
                        kTutorialPostHalfSize + margin) {
                    return true;
                }
            }
        }
        return false;
    }
    for (const Obstacle& obstacle : Obstacles()) {
        if (obstacle.height > ground + 0.6f &&
            std::abs(x - obstacle.centerX) <= obstacle.halfWidth + margin &&
            std::abs(z - obstacle.centerZ) <= obstacle.halfDepth + margin) {
            return true;
        }
    }
    for (const FixedObstacle& obstacle : kFixedObstacles) {
        // その場所の地面から体が届く高さにある構造物だけを通行不可にする。
        // 通路の手すりは通路上では塞ぎ、通路の下では塞がない。
        if (obstacle.baseY <= ground + 0.6f &&
            obstacle.topY > ground + 0.6f &&
            x >= obstacle.minimumX - margin &&
            x <= obstacle.maximumX + margin &&
            z >= obstacle.minimumZ - margin &&
            z <= obstacle.maximumZ + margin) {
            return true;
        }
    }
    return false;
}

void ResolveCameraCollision(VECTOR& cameraPosition, const VECTOR& targetPosition)
{
    const VECTOR toCamera = VSub(cameraPosition, targetPosition);
    const float distance = VSize(toCamera);
    if (distance >= 0.001f) {
        const VECTOR direction = VScale(toCamera, 1.0f / distance);
        const float hitDistance = CameraRaycastDistance(
            targetPosition, direction, distance, 0.35f);
        if (hitDistance >= 0.0f) {
            // 壁の手前で止め、めり込みと画面の真っ暗化を避ける。
            // 下限を大きくすると近い壁の内側へ入ってしまうため、
            // 実際の距離を超えない範囲で止める。
            const float safeDistance =
                std::clamp(hitDistance - 0.05f, 0.02f, distance);
            cameraPosition =
                VAdd(targetPosition, VScale(direction, safeDistance));
        }
    }
    cameraPosition.y = std::max(
        cameraPosition.y,
        SupportHeightAt(cameraPosition.x, cameraPosition.z,
                        cameraPosition.y) +
            0.8f);
}

} // namespace Arena
