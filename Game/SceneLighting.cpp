/// @file SceneLighting.cpp
/// @brief 方向光・点光源・シャドウマップの実装。
/// @details ステージは頂点色へ光を焼き込んであるため、ライティングは
///          不透明面とモデルだけに限定して二重に暗くならない強さにする。
///          発光ポリゴン・空・UIは従来どおりライティング無効で描く。

#include "SceneLighting.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>

#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"

namespace {

/// @brief 点光源の候補。既存の非常灯・端末・反応炉の位置と色に合わせる。
struct PointLightCandidate {
    VECTOR position;
    float red;
    float green;
    float blue;
    bool isPulsing; ///< 非常灯のように明滅させるか。
};

const std::array<PointLightCandidate, 5> kPointLights{{
    {VGet(0.0f, 7.0f, 0.0f), 1.0f, 0.73f, 0.27f, false},    // 反応炉の金
    {VGet(0.0f, 6.0f, -31.0f), 1.0f, 0.20f, 0.13f, true},   // 北門の非常灯
    {VGet(24.0f, 5.0f, 0.0f), 0.0f, 0.80f, 0.71f, false},   // 東デッキの端末
    {VGet(-24.0f, 5.0f, 0.0f), 0.0f, 0.80f, 0.71f, false},  // 西ドックの端末
    {VGet(0.0f, 5.0f, 31.0f), 1.0f, 0.59f, 0.26f, true},    // 南入口の警告灯
}};

/// @brief 同時に使える点光源の数。標準ライトと合わせて上限3つ。
constexpr int kPointLightCount = 2;

int g_shadowMapHandle = -1;
int g_shadowMapResolution = 0;
bool g_shadowMapFailed = false;
bool g_isShadowActive = false;
bool g_isDynamicLightingActive = false;
bool g_isInShadowPass = false;

/// @brief 点光源1枠分の現在の割り当てと切り替えの進み具合。
/// @details 近い2つへの割り当てが入れ替わる瞬間に位置と色が跳ぶと
///          明るさが点滅して見えるため、短時間で移し替える。
struct PointLightState {
    int candidateIndex = -1;
    VECTOR fromPosition = VGet(0.0f, 5.0f, 0.0f);
    float fromRed = 0.0f;
    float fromGreen = 0.0f;
    float fromBlue = 0.0f;
    float blend = 1.0f; ///< 切り替えの進み具合。1で完了。
};
std::array<PointLightState, kPointLightCount> g_pointLightStates{};
float g_lastApplyElapsedSeconds = -1.0f;
std::array<int, kPointLightCount> g_pointLightHandles{{-1, -1}};

/// @brief ボリュメトリックの散乱に使う光源の現在の状態。
/// @details DxLibのライトは同時に3つまでだが、霧の中の散乱は
///          シェーダー側で計算するため、非常灯・端末・反応炉・
///          警告灯の5つ全てを渡せる。Apply が毎フレーム更新する。
struct VolumetricLightData {
    VECTOR directionToLight = VGet(0.0f, 1.0f, 0.0f);
    float directionalIntensity = 0.0f;
    float directionalRed = 1.0f;
    float directionalGreen = 1.0f;
    float directionalBlue = 1.0f;
    std::array<VECTOR, kPointLights.size()> pointPositions{};
    std::array<float, kPointLights.size()> pointRed{};
    std::array<float, kPointLights.size()> pointGreen{};
    std::array<float, kPointLights.size()> pointBlue{};
    std::array<float, kPointLights.size()> pointIntensity{};
    float pointRange = 30.0f;
};
VolumetricLightData g_volumetricLights;

/// @brief マテリアルの元の色。影の下限と明るさ倍率を付け直すときに使う。
/// @details 下限や倍率を変えたときにも追従できるよう、元の値を覚えておく。
struct OriginalMaterialColors {
    COLOR_F diffuse;
    COLOR_F ambient;
    COLOR_F specular;
    COLOR_F emissive;
};
std::unordered_map<std::int64_t, OriginalMaterialColors>
    g_originalMaterialColors;

/// @brief モデルハンドルが別のモデルへ使い回されたかを見分ける目印。
/// @details ハンドル番号だけで元の色を覚えると、モデルを差し替えて
///          同じ番号が再利用されたときに前のモデルの色が残る。
struct ModelFingerprint {
    int materialCount = -1;
    int textureCount = -1;
    const char* firstTextureName = nullptr;
};
std::unordered_map<int, ModelFingerprint> g_modelFingerprints;

/// @brief 設定のヨー・ピッチから光源へ向かう単位ベクトルを求める。
/// @details Arena の頂点色シェーディングと同じ向きの定義にそろえる。
VECTOR DirectionToLight(const LightsTuning& lights)
{
    const float yaw = lights.directionalYawDegrees * DX_PI_F / 180.0f;
    const float pitch = lights.directionalPitchDegrees * DX_PI_F / 180.0f;
    return VGet(std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                std::cos(yaw) * std::cos(pitch));
}

COLOR_F ScaledColor(const TuningColor& color, float scale)
{
    return GetColorF(std::clamp(color.red / 255.0f * scale, 0.0f, 1.0f),
                     std::clamp(color.green / 255.0f * scale, 0.0f, 1.0f),
                     std::clamp(color.blue / 255.0f * scale, 0.0f, 1.0f),
                     1.0f);
}

/// @brief 解像度を2の累乗へ丸める。シャドウマップの推奨に合わせる。
int NormalizeResolution(int resolution)
{
    if (resolution <= 512) {
        return 512;
    }
    if (resolution <= 1024) {
        return 1024;
    }
    if (resolution <= 2048) {
        return 2048;
    }
    return 4096;
}

/// @brief 点光源ハンドルを用意する。失敗しても方向光だけで続行する。
bool EnsurePointLightHandles()
{
    bool isReady = true;
    for (int& handle : g_pointLightHandles) {
        if (handle == -1) {
            handle = CreatePointLightHandle(VGet(0.0f, 5.0f, 0.0f), 30.0f,
                                            1.25f, 0.06f, 0.008f);
        }
        if (handle == -1) {
            isReady = false;
        }
    }
    return isReady;
}

void DisablePointLights()
{
    for (const int handle : g_pointLightHandles) {
        if (handle != -1) {
            SetLightEnableHandle(handle, FALSE);
        }
    }
}

} // namespace

namespace SceneLighting {

namespace {

// ソフトシャドウの内部処理。実装はファイル後半にある。
bool TryBeginSoftShadowPass(const TuningValues& tuning,
                            const VECTOR& focusPosition);
void EndSoftShadowPass();
bool SoftShadowIsActive();
bool SoftShadowInDepthPass();
void ResetSoftShadowFrameState();
void ReleaseSoftShadowResources();

// ボリュメトリックの内部処理。実装はファイル後半にある。
bool VolumetricInDepthPass();
void DrawVolumetricCasterModel(int modelHandle);
void ReleaseVolumetricResources();

} // namespace

void Apply(const TuningValues& tuning, const VECTOR& focusPosition,
           float elapsedSeconds)
{
    const LightsTuning& lights = tuning.lights;
    g_isDynamicLightingActive = lights.dynamicLightingEnabled;
    // テクスチャ補間。異方性フィルタの公開APIが無いため、
    // バイリニア補間で斜め面のちらつきを抑える。
    SetDrawMode(lights.textureFilterEnabled ? DX_DRAWMODE_BILINEAR
                                            : DX_DRAWMODE_NEAREST);
    // 頂点単位ではなくピクセル単位で光を計算する。大きな面や
    // 点光源の近くでもハイライトと陰影の階調が滑らかになる。
    // シェーダー品質が軽量のときは従来の頂点単位へ戻す。
    SetUsePixelLighting(lights.shaderLightingEnabled &&
                                tuning.shader.quality > 0
                            ? TRUE
                            : FALSE);
    if (!g_isDynamicLightingActive) {
        SetUseLighting(FALSE);
        SetLightEnable(FALSE);
        DisablePointLights();
        g_isShadowActive = false;
        // 光源が無い間も霧の環境散乱だけは残し、光の筋は消す。
        g_volumetricLights.directionalIntensity = 0.0f;
        g_volumetricLights.pointIntensity.fill(0.0f);
        return;
    }

    // 標準ライトを方向光にする。影の方向もこれにそろえる。
    const VECTOR toLight = DirectionToLight(lights);
    ChangeLightTypeDir(VScale(toLight, -1.0f));
    SetLightEnable(TRUE);
    // 頂点色へ焼き込んだ明るさが基準になるため、ライティング全体の
    // 倍率は1前後に収める。環境光を厚くして影の中や光の当たらない面が
    // 黒く潰れないようにし、影の濃さは環境光の下限で調整する。
    const float brightness = std::clamp(lights.brightness, 0.2f, 3.0f);
    const float shadowStrength =
        std::clamp(lights.shadowStrength, 0.0f, 1.0f);
    SetLightDifColor(ScaledColor(lights.directionalColor,
                                 0.65f * lights.directionalIntensity *
                                     brightness));
    const float hemisphere = std::clamp(
        lights.hemisphereLightStrength, 0.0f, 2.0f);
    // 空側の色を少し青く寄せ、地面側の暖色と分けることで、
    // 環境光が一色で塗りつぶしたように見えるのを避ける。
    SetLightAmbColor(GetColorF(
        std::clamp(lights.ambientColor.red / 255.0f * 0.42f *
                       lights.ambientIntensity * brightness,
                   0.0f, 1.0f),
        std::clamp(lights.ambientColor.green / 255.0f * 0.46f *
                       lights.ambientIntensity * brightness,
                   0.0f, 1.0f),
        std::clamp(lights.ambientColor.blue / 255.0f *
                           (0.46f + 0.22f * hemisphere) *
                           lights.ambientIntensity * brightness,
                   0.0f, 1.0f),
        1.0f));
    // PBR寄りの鏡面反射。粗さが低いほど強く鋭いハイライトにし、
    // 金属面の光の回り込みを近似する（法線マップは生成テクスチャ側）。
    const float roughness = std::clamp(lights.materialRoughness, 0.0f, 1.0f);
    const float metalness =
        std::clamp(lights.materialMetalness, 0.0f, 1.0f);
    const float environmentReflection = std::clamp(
        lights.environmentReflectionStrength, 0.0f, 2.0f);
    // GGXに近い見え方を、粗さによる反射の広がりと金属感による
    // 反射の強さへ置き換える。材質側の鏡面指数も同じ粗さで決める。
    const float specularScale =
        std::clamp(lights.materialSpecularStrength, 0.0f, 2.0f) *
        (0.35f + 0.65f * (1.0f - roughness) * (1.0f - roughness)) *
        (0.75f + 0.55f * metalness) *
        (0.8f + 0.35f * environmentReflection) * brightness;
    SetLightSpcColor(ScaledColor(lights.directionalColor,
                                 0.55f * specularScale));
    // 影の濃さで環境光を下げすぎると、影の中が真っ黒になって
    // テクスチャを塗りつぶしてしまう。shadowFloor を下限にして、
    // 影の中でも環境光が必ず残るようにする。
    const float shadowFloor = std::clamp(lights.shadowFloor, 0.0f, 1.0f);
    const float globalAmbientScale = std::clamp(
        std::max((1.15f - 0.65f * shadowStrength) *
                     lights.ambientIntensity * brightness *
                     (0.72f + 0.38f * hemisphere),
                 shadowFloor * brightness),
        0.0f, 1.35f);
    // 地面から跳ね返る暖色を全体の環境光へ残し、影の中でも
    // 青一色や真っ黒へ潰れないようにする。
    SetGlobalAmbientLight(GetColorF(
        std::clamp(lights.ambientColor.red / 255.0f *
                       globalAmbientScale * (0.92f + 0.10f * hemisphere),
                   0.0f, 1.0f),
        std::clamp(lights.ambientColor.green / 255.0f *
                       globalAmbientScale * 0.88f,
                   0.0f, 1.0f),
        std::clamp(lights.ambientColor.blue / 255.0f *
                       globalAmbientScale * 0.82f,
                   0.0f, 1.0f),
        1.0f));

    // ボリュメトリック用に、方向光と点光源5つ全ての状態を残す。
    // 明滅は非常灯・警告灯だけに掛け、表面の点光源とそろえる。
    {
        const float pulse = 0.82f + 0.18f * std::sin(elapsedSeconds * 2.4f);
        g_volumetricLights.directionToLight = toLight;
        g_volumetricLights.directionalIntensity =
            0.65f * lights.directionalIntensity * brightness;
        g_volumetricLights.directionalRed =
            lights.directionalColor.red / 255.0f;
        g_volumetricLights.directionalGreen =
            lights.directionalColor.green / 255.0f;
        g_volumetricLights.directionalBlue =
            lights.directionalColor.blue / 255.0f;
        g_volumetricLights.pointRange =
            std::max(lights.pointLightRange, 1.0f);
        for (size_t i = 0; i < kPointLights.size(); ++i) {
            const PointLightCandidate& candidate = kPointLights[i];
            g_volumetricLights.pointPositions[i] = candidate.position;
            g_volumetricLights.pointRed[i] = candidate.red;
            g_volumetricLights.pointGreen[i] = candidate.green;
            g_volumetricLights.pointBlue[i] = candidate.blue;
            g_volumetricLights.pointIntensity[i] =
                lights.pointLightIntensity * brightness *
                (candidate.isPulsing ? pulse : 1.0f);
        }
    }
    if (!EnsurePointLightHandles()) {
        return;
    }
    // 注視点に近い2つだけを有効化し、残りは光だまり表現に任せる。
    std::array<int, kPointLights.size()> order{};
    for (size_t i = 0; i < order.size(); ++i) {
        order[i] = static_cast<int>(i);
    }
    std::sort(order.begin(), order.end(), [&focusPosition](int left, int right) {
        const VECTOR leftDifference =
            VSub(kPointLights[static_cast<size_t>(left)].position, focusPosition);
        const VECTOR rightDifference =
            VSub(kPointLights[static_cast<size_t>(right)].position, focusPosition);
        return VDot(leftDifference, leftDifference) <
               VDot(rightDifference, rightDifference);
    });
    const float pulse = 0.82f + 0.18f * std::sin(elapsedSeconds * 2.4f);
    // 経過秒の差から切り替えを進める。画面が切り替わって秒が
    // 巻き戻った場合は、その場で新しい割り当てへ合わせる。
    float applyDelta = elapsedSeconds - g_lastApplyElapsedSeconds;
    g_lastApplyElapsedSeconds = elapsedSeconds;
    const bool shouldSnap = applyDelta < 0.0f || applyDelta > 0.25f;
    if (shouldSnap) {
        applyDelta = 0.0f;
    }
    for (int slot = 0; slot < kPointLightCount; ++slot) {
        const int candidateIndex = order[static_cast<size_t>(slot)];
        const PointLightCandidate& candidate =
            kPointLights[static_cast<size_t>(candidateIndex)];
        const int handle = g_pointLightHandles[static_cast<size_t>(slot)];
        PointLightState& state =
            g_pointLightStates[static_cast<size_t>(slot)];
        if (state.candidateIndex != candidateIndex) {
            // 現在の見え方を起点にして、新しい光源へ移し替える。
            const float rate = state.blend * state.blend *
                               (3.0f - 2.0f * state.blend);
            const PointLightCandidate* previous =
                state.candidateIndex >= 0
                    ? &kPointLights[static_cast<size_t>(
                          state.candidateIndex)]
                    : nullptr;
            state.fromPosition =
                previous != nullptr
                    ? VAdd(VScale(state.fromPosition, 1.0f - rate),
                           VScale(previous->position, rate))
                    : candidate.position;
            state.fromRed =
                previous != nullptr
                    ? state.fromRed * (1.0f - rate) + previous->red * rate
                    : candidate.red;
            state.fromGreen =
                previous != nullptr
                    ? state.fromGreen * (1.0f - rate) +
                          previous->green * rate
                    : candidate.green;
            state.fromBlue =
                previous != nullptr
                    ? state.fromBlue * (1.0f - rate) +
                          previous->blue * rate
                    : candidate.blue;
            state.candidateIndex = candidateIndex;
            state.blend = shouldSnap || previous == nullptr ? 1.0f : 0.0f;
        }
        state.blend = std::clamp(state.blend + applyDelta / 0.35f,
                                 0.0f, 1.0f);
        const float blendRate = state.blend * state.blend *
                                (3.0f - 2.0f * state.blend);
        const VECTOR lightPosition =
            VAdd(VScale(state.fromPosition, 1.0f - blendRate),
                 VScale(candidate.position, blendRate));
        const float lightRed =
            state.fromRed * (1.0f - blendRate) + candidate.red * blendRate;
        const float lightGreen = state.fromGreen * (1.0f - blendRate) +
                                 candidate.green * blendRate;
        const float lightBlue =
            state.fromBlue * (1.0f - blendRate) + candidate.blue * blendRate;
        // 移し替えの途中は少し落とし、光が移動して見えないようにする。
        const float transitionDip =
            0.72f + 0.28f * std::abs(state.blend * 2.0f - 1.0f);
        const float intensity = lights.pointLightIntensity * brightness *
                                (candidate.isPulsing ? pulse : 1.0f) *
                                transitionDip;
        SetLightPositionHandle(handle, lightPosition);
        // 距離の二乗に近い減衰にして、光源の近くは明るく、
        // 離れるにつれて自然に弱まるようにする。
        const float range = std::max(lights.pointLightRange, 1.0f);
        SetLightRangeAttenHandle(handle, range, 1.0f,
                                 2.2f / range,
                                 2.6f / (range * range));
        SetLightDifColorHandle(
            handle, GetColorF(std::clamp(lightRed * intensity, 0.0f, 1.0f),
                              std::clamp(lightGreen * intensity, 0.0f, 1.0f),
                              std::clamp(lightBlue * intensity, 0.0f, 1.0f),
                              1.0f));
        SetLightSpcColorHandle(
            handle,
            GetColorF(std::clamp(lightRed * intensity * 0.4f *
                                     specularScale, 0.0f, 1.0f),
                      std::clamp(lightGreen * intensity * 0.4f *
                                     specularScale, 0.0f, 1.0f),
                      std::clamp(lightBlue * intensity * 0.4f *
                                     specularScale, 0.0f, 1.0f),
                      1.0f));
        SetLightAmbColorHandle(
            handle,
            GetColorF(std::clamp(lightRed * intensity * 0.18f, 0.0f, 1.0f),
                      std::clamp(lightGreen * intensity * 0.18f, 0.0f, 1.0f),
                      std::clamp(lightBlue * intensity * 0.18f, 0.0f, 1.0f),
                      1.0f));
        SetLightEnableHandle(handle, TRUE);
    }
}

bool BeginShadowPass(const TuningValues& tuning,
                     const VECTOR& focusPosition)
{
    const LightsTuning& lights = tuning.lights;
    g_isShadowActive = false;
    g_isInShadowPass = false;
    ResetSoftShadowFrameState();
    if (!lights.dynamicLightingEnabled || !lights.shadowEnabled) {
        return false;
    }
    // ソフトシャドウが使える環境では自前の深度テクスチャへ描く。
    // シェーダーや描画先が用意できない場合は下の従来方式へ戻る。
    if (TryBeginSoftShadowPass(tuning, focusPosition)) {
        g_isShadowActive = true;
        g_isInShadowPass = true;
        return true;
    }
    const int resolution = NormalizeResolution(lights.shadowResolution);
    if (g_shadowMapHandle != -1 && resolution != g_shadowMapResolution) {
        DeleteShadowMap(g_shadowMapHandle);
        g_shadowMapHandle = -1;
        g_shadowMapFailed = false;
    }
    if (g_shadowMapHandle == -1) {
        if (g_shadowMapFailed) {
            return false;
        }
        g_shadowMapHandle = MakeShadowMap(resolution, resolution);
        if (g_shadowMapHandle == -1) {
            // 毎フレーム再試行せず、影なしの従来描画で続行する。
            g_shadowMapFailed = true;
            DebugLog::Write(
                "Lighting: シャドウマップ作成に失敗したため影なしで進みます\n");
            return false;
        }
        g_shadowMapResolution = resolution;
    }

    // 影の範囲は注視点まわりへ絞り、解像度を有効に使う。
    const float halfArea = std::clamp(lights.shadowAreaSize, 16.0f, 90.0f) * 0.5f;
    // 影の範囲の中心をシャドウマップのテクセル単位へそろえる。
    // 注視点にそのまま追従させると、移動のたびに影の境界が
    // テクセル単位で跳び、敵の明るさが点滅して見える。
    const float texelSize =
        (halfArea * 2.0f) / static_cast<float>(resolution);
    const auto snapToTexel = [texelSize](float value) {
        return texelSize > 0.0f
                   ? std::floor(value / texelSize) * texelSize
                   : value;
    };
    const VECTOR center = VGet(
        snapToTexel(std::clamp(focusPosition.x, -34.0f, 34.0f)), 0.0f,
        snapToTexel(std::clamp(focusPosition.z, -34.0f, 34.0f)));
    SetShadowMapDrawArea(g_shadowMapHandle,
                         VGet(center.x - halfArea, -2.0f, center.z - halfArea),
                         VGet(center.x + halfArea, 24.0f, center.z + halfArea));
    SetShadowMapLightDirection(g_shadowMapHandle,
                               VScale(DirectionToLight(lights), -1.0f));
    if (ShadowMap_DrawSetup(g_shadowMapHandle) != 0) {
        g_shadowMapFailed = true;
        DebugLog::Write(
            "Lighting: シャドウマップ描画開始に失敗したため影なしで進みます\n");
        return false;
    }
    g_isShadowActive = true;
    g_isInShadowPass = true;
    return true;
}

void EndShadowPass()
{
    if (SoftShadowInDepthPass()) {
        EndSoftShadowPass();
    } else if (g_isShadowActive) {
        ShadowMap_DrawEnd();
    }
    g_isInShadowPass = false;
}

bool IsInShadowPass()
{
    return g_isInShadowPass;
}


namespace {

/// @brief マテリアル名から髪・布・目・肌を見分ける。
/// @details 名前で見分けられないモデルでは従来どおりの質感になる。
///          目の描き込みや頬の赤みの形そのものはテクスチャ側の
///          仕事で、ここでは色と発光だけを寄せる。
enum class MaterialKind { Other, Hair, Cloth, Eye, Skin };

MaterialKind ClassifyMaterial(const char* name)
{
    if (name == nullptr) {
        return MaterialKind::Other;
    }
    std::string lowered(name);
    for (char& character : lowered) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    const auto contains = [&lowered](const char* keyword) {
        return lowered.find(keyword) != std::string::npos;
    };
    if (contains("eye") || contains("iris") || contains("pupil") ||
        contains("目") || contains("瞳")) {
        return MaterialKind::Eye;
    }
    if (contains("hair") || contains("ahoge") || contains("ponytail") ||
        contains("twin") || contains("braid") || contains("bang") ||
        contains("髪")) {
        return MaterialKind::Hair;
    }
    if (contains("skin") || contains("face") || contains("cheek") ||
        contains("肌") || contains("顔") || contains("頬")) {
        return MaterialKind::Skin;
    }
    if (contains("cloth") || contains("skirt") || contains("dress") ||
        contains("sleeve") || contains("coat") || contains("cape") ||
        contains("frill") || contains("apron") || contains("服") ||
        contains("スカート") || contains("袖")) {
        return MaterialKind::Cloth;
    }
    return MaterialKind::Other;
}

} // namespace

void ApplyModelShadowFloor(int modelHandle, const TuningValues& tuning,
                           float brightnessScale)
{
    if (modelHandle == -1) {
        return;
    }
    const float floorValue =
        std::clamp(tuning.lights.shadowFloor, 0.0f, 1.0f);
    const float brightness = std::clamp(brightnessScale, 0.05f, 2.0f);
    const float roughness =
        std::clamp(tuning.lights.materialRoughness, 0.0f, 1.0f);
    const float metalness =
        std::clamp(tuning.lights.materialMetalness, 0.0f, 1.0f);
    const float environmentReflection = std::clamp(
        tuning.lights.environmentReflectionStrength, 0.0f, 2.0f);
    const float specularStrength = std::clamp(
        tuning.lights.materialSpecularStrength, 0.0f, 2.0f);
    // 粗さが低いほど鋭く、高いほど広く弱いハイライトにする。
    float specularPower =
        4.0f + 124.0f * (1.0f - roughness) * (1.0f - roughness);
    // トゥーン表示。明暗の滑らかな階調を、素材色そのままの平たい面と
    // 光の当たる面の2色寄りへ寄せる。段階数が少ないほど平たく、
    // 多いほど従来の滑らかな階調へ近づく。切るか強さ0で従来どおり。
    const float toonFlatten =
        tuning.lights.toonEnabled
            ? std::clamp(tuning.lights.toonStrength, 0.0f, 1.0f) *
                  (1.15f - 0.17f * std::clamp(tuning.lights.toonSteps,
                                               2, 5))
            : 0.0f;
    if (toonFlatten > 0.01f) {
        // ハイライトは広くぼかさず、小さく硬く出す。ただし明るい服で
        // 白く飛ぶ原因にもなるため、鋭さと強さには上限を付ける。
        specularPower += (160.0f - specularPower) * toonFlatten;
    }
    const float toonBlend =
        tuning.lights.toonEnabled
            ? std::clamp(tuning.lights.toonStrength, 0.0f, 1.0f)
            : 0.0f;
    const float toonShadeBrightness = std::clamp(
        tuning.lights.toonShadeBrightness, 0.05f, 1.0f);
    const float toonMaxBrightness = std::clamp(
        tuning.lights.toonMaxBrightness, 0.5f, 1.2f);
    const auto scaled = [brightness](const COLOR_F& color) {
        return GetColorF(std::clamp(color.r * brightness, 0.0f, 1.0f),
                         std::clamp(color.g * brightness, 0.0f, 1.0f),
                         std::clamp(color.b * brightness, 0.0f, 1.0f),
                         color.a);
    };
    const int materialCount = MV1GetMaterialNum(modelHandle);
    {
        // 同じハンドル番号が別のモデルへ使い回されていたら、
        // 前のモデルの元の色を捨てて読み直す。
        ModelFingerprint fingerprint;
        fingerprint.materialCount = materialCount;
        fingerprint.textureCount = MV1GetTextureNum(modelHandle);
        fingerprint.firstTextureName =
            fingerprint.textureCount > 0
                ? MV1GetTextureName(modelHandle, 0)
                : nullptr;
        const auto foundFingerprint =
            g_modelFingerprints.find(modelHandle);
        if (foundFingerprint != g_modelFingerprints.end() &&
            (foundFingerprint->second.materialCount !=
                 fingerprint.materialCount ||
             foundFingerprint->second.textureCount !=
                 fingerprint.textureCount ||
             foundFingerprint->second.firstTextureName !=
                 fingerprint.firstTextureName)) {
            for (int index = 0;
                 index < foundFingerprint->second.materialCount; ++index) {
                const std::int64_t key =
                    (static_cast<std::int64_t>(modelHandle) << 32) |
                    static_cast<std::uint32_t>(index);
                g_originalMaterialColors.erase(key);
            }
        }
        g_modelFingerprints[modelHandle] = fingerprint;
    }
    for (int index = 0; index < materialCount; ++index) {
        const std::int64_t key =
            (static_cast<std::int64_t>(modelHandle) << 32) |
            static_cast<std::uint32_t>(index);
        const auto found = g_originalMaterialColors.find(key);
        OriginalMaterialColors original;
        if (found == g_originalMaterialColors.end()) {
            original.diffuse = MV1GetMaterialDifColor(modelHandle, index);
            original.ambient = MV1GetMaterialAmbColor(modelHandle, index);
            original.specular = MV1GetMaterialSpcColor(modelHandle, index);
            original.emissive = MV1GetMaterialEmiColor(modelHandle, index);
            g_originalMaterialColors.emplace(key, original);
        } else {
            original = found->second;
        }
        const MaterialKind materialKind =
            ClassifyMaterial(MV1GetMaterialName(modelHandle, index));
        const float hairHighlight = std::clamp(
            tuning.lights.hairHighlightStrength, 0.0f, 1.5f);
        const float clothSoftness =
            std::clamp(tuning.lights.clothSoftness, 0.0f, 1.0f);
        // 元の色味は残しつつ明るさ倍率を掛け、環境光には影の中の
        // 下限（倍率ぶん暗くした値）を付ける。自己発光の強い素材でも
        // 倍率で落とせるため、モデルだけ浮いて明るくならない。
        // 金属ほど拡散光を抑え、反射へ素材色を回す。
        // トゥーン時は拡散光の階調を抑え、その分を素材色の平たい
        // 環境光へ回すことで、影側が素材色の1色に寄る。
        const float diffuseScale = brightness * (1.0f - 0.38f * metalness) *
                                   (1.0f - 0.55f * toonFlatten);
        // 彩度を少し上げ、平たい面でも色が沈まないようにする。
        // 明るい素材では彩度上げが各チャンネルを上限へ押し付けて
        // 白く飛ばすため、明るいほど彩度上げを弱める。
        const float diffuseLuminance = 0.2126f * original.diffuse.r +
                                       0.7152f * original.diffuse.g +
                                       0.0722f * original.diffuse.b;
        const auto toonDiffuse = [&](float channel) {
            const float saturated =
                channel + (channel - diffuseLuminance) * 0.35f *
                              toonFlatten *
                              (1.0f - std::clamp(diffuseLuminance,
                                                 0.0f, 1.0f));
            return std::clamp(saturated * diffuseScale, 0.0f, 1.0f);
        };
        float diffuseRed = toonDiffuse(original.diffuse.r);
        float diffuseGreen = toonDiffuse(original.diffuse.g);
        float diffuseBlue = toonDiffuse(original.diffuse.b);
        if (materialKind == MaterialKind::Skin) {
            // 肌・顔は赤みを少し足して頬の色味へ寄せる。頬の赤みの
            // 位置や形そのものはテクスチャ側の仕事で、ここでは
            // 全体の色味だけを暖かくする。
            const float warmth =
                std::clamp(tuning.lights.skinWarmth, 0.0f, 1.0f);
            diffuseRed = std::clamp(diffuseRed * (1.0f + 0.12f * warmth),
                                    0.0f, 1.0f);
            diffuseBlue = std::clamp(diffuseBlue * (1.0f - 0.10f * warmth),
                                     0.0f, 1.0f);
        }
        const float ambientFloor = floorValue * brightness;
        // 影側は素材色を落とした1色にする。以前は影の下限が素材に
        // よらない灰色で、明るい服では環境光だけで白く飛び、暗い髪は
        // 灰色に持ち上がって明暗の境目が潰れていた。下限にも素材色を
        // 掛け、影側の明るさはエディタの値で決める。環境光の合計が
        // およそ1.35倍になる分を割り引いて、見た目の割合へそろえる。
        const auto ambientChannel = [&](float ambient, float diffuse) {
            const float legacy = std::max(
                ambient * brightness,
                ambientFloor *
                    (0.25f + 0.75f * std::clamp(diffuse, 0.0f, 1.0f)));
            float shadeScale = toonShadeBrightness;
            if (materialKind == MaterialKind::Hair) {
                // 髪は影側を少し落として束感を出す。
                shadeScale *= 1.0f - 0.25f * hairHighlight;
            } else if (materialKind == MaterialKind::Cloth) {
                // 布は影側を少し持ち上げ、硬い質感を減らす。
                shadeScale *= 1.0f + 0.3f * clothSoftness;
            }
            const float toonAmbient =
                diffuse * shadeScale * brightness / 1.35f;
            return std::clamp(legacy * (1.0f - toonBlend) +
                                  toonAmbient * toonBlend,
                              0.0f, 1.0f);
        };
        const float ambientRed =
            ambientChannel(original.ambient.r, original.diffuse.r);
        const float ambientGreen =
            ambientChannel(original.ambient.g, original.diffuse.g);
        const float ambientBlue =
            ambientChannel(original.ambient.b, original.diffuse.b);
        // 明るさの上限。環境光の寄与と拡散光の寄与の見積もりが上限を
        // 超える素材だけ、拡散・環境・反射を同じ割合で落とす。
        // 明るい服の質感を残したまま白飛びだけを止めるための処理で、
        // 暗い素材には効かない。
        const float ambientLuminance = 0.2126f * ambientRed +
                                       0.7152f * ambientGreen +
                                       0.0722f * ambientBlue;
        const float diffuseMaterialLuminance =
            0.2126f * diffuseRed + 0.7152f * diffuseGreen +
            0.0722f * diffuseBlue;
        const float estimatedPeak =
            ambientLuminance * 1.35f + diffuseMaterialLuminance * 0.85f;
        const float capScale =
            estimatedPeak > toonMaxBrightness && toonBlend > 0.01f
                ? 1.0f - toonBlend *
                             (1.0f - toonMaxBrightness / estimatedPeak)
                : 1.0f;
        MV1SetMaterialDifColor(
            modelHandle, index,
            GetColorF(diffuseRed * capScale, diffuseGreen * capScale,
                      diffuseBlue * capScale, original.diffuse.a));
        MV1SetMaterialAmbColor(
            modelHandle, index,
            GetColorF(ambientRed * capScale, ambientGreen * capScale,
                      ambientBlue * capScale, original.ambient.a));
        float materialSpecularScale = 1.0f;
        float materialSpecularPower = specularPower;
        if (materialKind == MaterialKind::Hair) {
            // 髪のハイライト帯。小さく鋭く、影との差で束が読める。
            materialSpecularScale = 1.0f + 1.2f * hairHighlight;
            materialSpecularPower = specularPower * 1.8f + 40.0f;
        } else if (materialKind == MaterialKind::Cloth) {
            // 布は広く弱い反射にして、プラスチック感を減らす。
            materialSpecularScale = 1.0f - 0.6f * clothSoftness;
            materialSpecularPower = specularPower * 0.35f + 4.0f;
        }
        const float reflectionScale =
            brightness * specularStrength * materialSpecularScale *
            (0.35f + 0.65f * environmentReflection) * capScale *
            (1.0f - 0.55f * toonFlatten);
        const auto reflectionChannel = [&](float specular,
                                           float diffuse) {
            const float dielectric = specular * 0.55f + 0.08f;
            const float metal = diffuse;
            return std::clamp(
                (dielectric * (1.0f - metalness) + metal * metalness) *
                    reflectionScale,
                0.0f, 1.0f);
        };
        MV1SetMaterialSpcColor(
            modelHandle, index,
            GetColorF(reflectionChannel(original.specular.r,
                                        original.diffuse.r),
                      reflectionChannel(original.specular.g,
                                        original.diffuse.g),
                      reflectionChannel(original.specular.b,
                                        original.diffuse.b),
                      original.specular.a));
        MV1SetMaterialSpcPower(modelHandle, index, materialSpecularPower);
        if (materialKind == MaterialKind::Eye) {
            // 目の発光。素材色をそのまま自己発光へ足し、暗い場面でも
            // 瞳が読めるようにする。虹彩の描き込み自体はテクスチャ側。
            const float glow =
                std::clamp(tuning.lights.eyeGlowStrength, 0.0f, 1.5f) *
                brightness * capScale;
            MV1SetMaterialEmiColor(
                modelHandle, index,
                GetColorF(std::clamp(original.emissive.r * brightness +
                                         original.diffuse.r * glow,
                                     0.0f, 1.0f),
                          std::clamp(original.emissive.g * brightness +
                                         original.diffuse.g * glow,
                                     0.0f, 1.0f),
                          std::clamp(original.emissive.b * brightness +
                                         original.diffuse.b * glow,
                                     0.0f, 1.0f),
                          original.emissive.a));
        } else {
            MV1SetMaterialEmiColor(modelHandle, index,
                                   scaled(original.emissive));
        }
    }
}

namespace {

/// @brief 色の輝度を保ったまま彩度だけを落とした灰色にする。
/// @details 白黒映画のように明暗の階調を残すため、単色へ置き換えず
///          各色の輝度（Rec.709）をそのまま灰色の明るさにする。
COLOR_F ToMonochromeColor(const COLOR_F& color)
{
    const float luminance = std::clamp(
        0.2126f * color.r + 0.7152f * color.g + 0.0722f * color.b,
        0.0f, 1.0f);
    return GetColorF(luminance, luminance, luminance, color.a);
}

/// @brief 彩度だけを落としたテクスチャ複製を返す。失敗時は-1。
/// @details 明暗は元のテクスチャのまま残るため、影やハイライトの
///          階調が消えない。複製は初回だけ作ってキャッシュし、
///          演出のたびに作り直さない。失敗したものも覚えて再試行しない。
std::unordered_map<std::string, int>& MonochromeCache()
{
    static std::unordered_map<std::string, int> cache;
    return cache;
}

int GetMonochromeTexture(int originalGraphHandle, const char* textureName)
{
    std::unordered_map<std::string, int>& monochromeCache =
        MonochromeCache();
    int width = 0;
    int height = 0;
    if (originalGraphHandle == -1 ||
        GetGraphSize(originalGraphHandle, &width, &height) != 0 ||
        width <= 0 || height <= 0) {
        return -1;
    }
    const std::string key = std::to_string(originalGraphHandle) + "|" +
                            (textureName != nullptr ? textureName : "") +
                            "|" + std::to_string(width) + "x" +
                            std::to_string(height);
    const auto found = monochromeCache.find(key);
    if (found != monochromeCache.end()) {
        return found->second;
    }
    int monochromeHandle = MakeScreen(width, height, TRUE);
    if (monochromeHandle != -1 &&
        GraphFilterBlt(originalGraphHandle, monochromeHandle,
                       DX_GRAPH_FILTER_HSB, 0, 0, -255, 0) != 0) {
        DeleteGraph(monochromeHandle);
        monochromeHandle = -1;
    }
    if (monochromeHandle == -1) {
        DebugLog::Write(
            "Lighting: モノクロ用テクスチャ複製に失敗したため元の色で描きます\n");
    }
    monochromeCache.emplace(key, monochromeHandle);
    return monochromeHandle;
}

} // namespace

void PrewarmMonochromeTextures(int modelHandle)
{
    if (modelHandle == -1) {
        return;
    }
    const int textureCount = MV1GetTextureNum(modelHandle);
    for (int index = 0; index < textureCount; ++index) {
        // 戻り値はキャッシュへ残るため、ここでは作るだけ。
        (void)GetMonochromeTexture(
            MV1GetTextureGraphHandle(modelHandle, index),
            MV1GetTextureName(modelHandle, index));
    }
}

ScopedModelMonochrome::ScopedModelMonochrome(int modelHandle)
    : modelHandle_(modelHandle)
{
    if (modelHandle_ == -1) {
        return;
    }
    const int materialCount = MV1GetMaterialNum(modelHandle_);
    originalMaterials_.reserve(
        static_cast<size_t>(std::max(materialCount, 0)));
    for (int index = 0; index < materialCount; ++index) {
        MaterialColors original;
        original.diffuse = MV1GetMaterialDifColor(modelHandle_, index);
        original.ambient = MV1GetMaterialAmbColor(modelHandle_, index);
        original.specular = MV1GetMaterialSpcColor(modelHandle_, index);
        original.emissive = MV1GetMaterialEmiColor(modelHandle_, index);
        originalMaterials_.push_back(original);
        // 影の下限で付けた環境光も含め、輝度を保った灰色へ寄せる。
        MV1SetMaterialDifColor(modelHandle_, index,
                               ToMonochromeColor(original.diffuse));
        MV1SetMaterialAmbColor(modelHandle_, index,
                               ToMonochromeColor(original.ambient));
        MV1SetMaterialSpcColor(modelHandle_, index,
                               ToMonochromeColor(original.specular));
        MV1SetMaterialEmiColor(modelHandle_, index,
                               ToMonochromeColor(original.emissive));
    }
    const int textureCount = MV1GetTextureNum(modelHandle_);
    for (int index = 0; index < textureCount; ++index) {
        const int originalGraphHandle =
            MV1GetTextureGraphHandle(modelHandle_, index);
        const int monochromeHandle = GetMonochromeTexture(
            originalGraphHandle, MV1GetTextureName(modelHandle_, index));
        if (monochromeHandle == -1) {
            continue;
        }
        originalTextures_.emplace_back(index, originalGraphHandle);
        MV1SetTextureGraphHandle(modelHandle_, index, monochromeHandle, TRUE);
    }
}

ScopedModelMonochrome::~ScopedModelMonochrome()
{
    if (modelHandle_ == -1) {
        return;
    }
    // 演出終了・スキップのどちらでも元の色へ確実に戻す。
    for (const auto& texture : originalTextures_) {
        MV1SetTextureGraphHandle(modelHandle_, texture.first, texture.second, TRUE);
    }
    for (size_t index = 0; index < originalMaterials_.size(); ++index) {
        const MaterialColors& original = originalMaterials_[index];
        const int materialIndex = static_cast<int>(index);
        MV1SetMaterialDifColor(modelHandle_, materialIndex, original.diffuse);
        MV1SetMaterialAmbColor(modelHandle_, materialIndex, original.ambient);
        MV1SetMaterialSpcColor(modelHandle_, materialIndex, original.specular);
        MV1SetMaterialEmiColor(modelHandle_, materialIndex, original.emissive);
    }
}

float ToonOutlineScaleFactor(const TuningValues& tuning)
{
    if (!tuning.lights.toonEnabled) {
        return 1.0f;
    }
    const float width =
        std::clamp(tuning.lights.toonOutlineWidth, 0.0f, 3.0f);
    const float strength =
        std::clamp(tuning.lights.toonStrength, 0.0f, 1.0f);
    if (width <= 0.01f || strength <= 0.01f) {
        return 1.0f;
    }
    // 既定の太さ1で約2.4%拡大する。以前の1.2%は輪郭光の拡大
    // （1.8%）より内側で、加算された輪郭光に覆われてほぼ見えなかった。
    // 太さ3で約6%まで太くなり、0で消える。
    return 1.0f + 0.024f * std::pow(width, 0.85f);
}

void BeginToonOutline(const TuningValues& tuning, int alpha)
{
    const TuningColor& color = tuning.lights.toonOutlineColor;
    // 輪郭色そのままで描く。ライティングと影を受けると暗い側で
    // 線が消えたり、明るい側で色が変わったりするため切る。
    SetReceiverEnabled(false);
    SetDrawBright(color.red, color.green, color.blue);
    SetDrawBlendMode(DX_BLENDMODE_ALPHA,
                     std::clamp(alpha, 0, 255));
    // 深度は書かない。後から描く本体が内側を覆い、縁だけが残る。
    SetWriteZBuffer3D(FALSE);
}

void EndToonOutline()
{
    SetWriteZBuffer3D(TRUE);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetDrawBright(255, 255, 255);
    SetReceiverEnabled(true);
}


namespace {

/// @brief 段階シェーディング用定数。shaders/toon_vs.hlsl と
///        shaders/toon_ps.hlsl の register(b4) と並びを合わせる。
/// @details DxLibが頂点シェーダーへ渡す定数は b0〜b3（共通・基本・
///          その他行列・ボーン行列）を使うため、自前分は b4 に置く。
struct ToonShaderParameters {
    float steps;
    float strength;
    float shadeBrightness;
    float maxBrightness;
    float shadowSoftness;
    float rimStrength;
    float alpha;
    float brightnessScale;
    float lightDirectionX;
    float lightDirectionY;
    float lightDirectionZ;
    float directionalIntensity;
    float lightRed;
    float lightGreen;
    float lightBlue;
    float ambientIntensity;
    float ambientRed;
    float ambientGreen;
    float ambientBlue;
    float outlineMode; ///< 0で本体、1で輪郭線。
    float outlineRed;
    float outlineGreen;
    float outlineBlue;
    float outlineWidth;
    float cameraX;
    float cameraY;
    float cameraZ;
    float specularStrength;
};

int g_toonVertexShaders[3] = {-1, -1, -1}; ///< 剛体・4ボーン・8ボーン。
int g_toonPixelShader = -1;
int g_toonConstantBuffer = -1;
bool g_toonShaderLoadTried = false;
bool g_toonShaderLoggedFallback = false;
ToonShaderParameters g_lastToonParameters{};
bool g_hasLastToonParameters = false;

/// @brief モデルごとの頂点形式の分類。-1は混在・未対応で近似表示。
std::unordered_map<int, int> g_toonVertexCategories;
std::unordered_map<int, ModelFingerprint> g_toonFingerprints;

void LoadToonShaders()
{
    if (g_toonShaderLoadTried) {
        return;
    }
    g_toonShaderLoadTried = true;
    // コンパイル済みバイナリが無い環境では読み込みが失敗し、
    // 近似表示へ戻る。エディタの「トゥーンレンダリング」から
    // fxc でコンパイルできる。
    g_toonVertexShaders[0] =
        LoadVertexShader("shaders/toon_vs_rigid.vso");
    g_toonVertexShaders[1] =
        LoadVertexShader("shaders/toon_vs_skin4.vso");
    g_toonVertexShaders[2] =
        LoadVertexShader("shaders/toon_vs_skin8.vso");
    g_toonPixelShader = LoadPixelShader("shaders/toon_ps.pso");
    if (g_toonPixelShader != -1) {
        g_toonConstantBuffer =
            CreateShaderConstantBuffer(sizeof(ToonShaderParameters));
    }
    if (g_toonPixelShader == -1 || g_toonConstantBuffer == -1) {
        if (!g_toonShaderLoggedFallback) {
            g_toonShaderLoggedFallback = true;
            DebugLog::Write(
                "Toon: 段階シェーディング用シェーダーを読み込めないため"
                "近似表示で進みます\n");
        }
    }
}

int ToonVertexCategory(int modelHandle)
{
    ModelFingerprint fingerprint;
    fingerprint.materialCount = MV1GetMaterialNum(modelHandle);
    fingerprint.textureCount = MV1GetTextureNum(modelHandle);
    fingerprint.firstTextureName =
        fingerprint.textureCount > 0
            ? MV1GetTextureName(modelHandle, 0)
            : nullptr;
    const auto foundFingerprint = g_toonFingerprints.find(modelHandle);
    if (foundFingerprint != g_toonFingerprints.end() &&
        foundFingerprint->second.materialCount ==
            fingerprint.materialCount &&
        foundFingerprint->second.textureCount ==
            fingerprint.textureCount &&
        foundFingerprint->second.firstTextureName ==
            fingerprint.firstTextureName) {
        const auto found = g_toonVertexCategories.find(modelHandle);
        if (found != g_toonVertexCategories.end()) {
            return found->second;
        }
    }
    g_toonFingerprints[modelHandle] = fingerprint;
    // モデル内の頂点形式が1種類にそろう場合だけオリジナルシェーダーで
    // 描く。混在モデルを1つの頂点シェーダーで描くと形式の違う部分が
    // 壊れるため、その場合は近似表示へ戻す（表示・非表示や半透明の
    // 扱いも MV1DrawModel のまま保てる）。
    int category = -1;
    const int triangleListCount = MV1GetTriangleListNum(modelHandle);
    for (int index = 0; index < triangleListCount; ++index) {
        const int vertexType =
            MV1GetTriangleListVertexType(modelHandle, index);
        int listCategory = -1;
        if (vertexType == DX_MV1_VERTEX_TYPE_1FRAME ||
            vertexType == DX_MV1_VERTEX_TYPE_NMAP_1FRAME) {
            listCategory = 0;
        } else if (vertexType == DX_MV1_VERTEX_TYPE_4FRAME ||
                   vertexType == DX_MV1_VERTEX_TYPE_NMAP_4FRAME) {
            listCategory = 1;
        } else if (vertexType == DX_MV1_VERTEX_TYPE_8FRAME ||
                   vertexType == DX_MV1_VERTEX_TYPE_NMAP_8FRAME) {
            listCategory = 2;
        }
        if (listCategory == -1 ||
            (category != -1 && category != listCategory)) {
            category = -1;
            break;
        }
        category = listCategory;
    }
    g_toonVertexCategories[modelHandle] = category;
    return category;
}

bool PrepareToonShader(int modelHandle, const TuningValues& tuning,
                       float brightnessScale, int alpha, bool isOutline)
{
    if (!tuning.lights.toonEnabled || !tuning.lights.toonShaderEnabled ||
        tuning.lights.toonStrength <= 0.01f || modelHandle == -1 ||
        g_isInShadowPass) {
        return false;
    }
    LoadToonShaders();
    const int category = ToonVertexCategory(modelHandle);
    if (category < 0 || category > 2 ||
        g_toonVertexShaders[category] == -1 ||
        g_toonPixelShader == -1 || g_toonConstantBuffer == -1) {
        return false;
    }
    const LightsTuning& lights = tuning.lights;
    const VECTOR toLight = DirectionToLight(lights);
    const VECTOR cameraPosition = GetCameraPosition();
    ToonShaderParameters parameters{};
    parameters.steps =
        static_cast<float>(std::clamp(lights.toonSteps, 2, 5));
    parameters.strength = std::clamp(lights.toonStrength, 0.0f, 1.0f);
    parameters.shadeBrightness =
        std::clamp(lights.toonShadeBrightness, 0.05f, 1.0f);
    parameters.maxBrightness =
        std::clamp(lights.toonMaxBrightness, 0.5f, 1.2f);
    parameters.shadowSoftness =
        std::clamp(lights.toonShadowSoftness, 0.0f, 0.5f);
    parameters.rimStrength =
        std::clamp(lights.modelRimLightStrength, 0.0f, 1.5f);
    parameters.alpha = std::clamp(alpha, 0, 255) / 255.0f;
    parameters.brightnessScale =
        std::clamp(brightnessScale, 0.05f, 2.0f);
    parameters.lightDirectionX = toLight.x;
    parameters.lightDirectionY = toLight.y;
    parameters.lightDirectionZ = toLight.z;
    parameters.directionalIntensity =
        lights.directionalIntensity *
        std::clamp(lights.brightness, 0.2f, 3.0f);
    parameters.lightRed = lights.directionalColor.red / 255.0f;
    parameters.lightGreen = lights.directionalColor.green / 255.0f;
    parameters.lightBlue = lights.directionalColor.blue / 255.0f;
    parameters.ambientIntensity = lights.ambientIntensity;
    parameters.ambientRed = lights.ambientColor.red / 255.0f;
    parameters.ambientGreen = lights.ambientColor.green / 255.0f;
    parameters.ambientBlue = lights.ambientColor.blue / 255.0f;
    parameters.outlineMode = isOutline ? 1.0f : 0.0f;
    parameters.outlineRed = lights.toonOutlineColor.red / 255.0f;
    parameters.outlineGreen = lights.toonOutlineColor.green / 255.0f;
    parameters.outlineBlue = lights.toonOutlineColor.blue / 255.0f;
    parameters.outlineWidth =
        std::clamp(lights.toonOutlineWidth, 0.0f, 3.0f);
    parameters.cameraX = cameraPosition.x;
    parameters.cameraY = cameraPosition.y;
    parameters.cameraZ = cameraPosition.z;
    parameters.specularStrength =
        std::clamp(lights.materialSpecularStrength, 0.0f, 2.0f);
    if (!g_hasLastToonParameters ||
        std::memcmp(&parameters, &g_lastToonParameters,
                    sizeof(parameters)) != 0) {
        auto* buffer = static_cast<ToonShaderParameters*>(
            GetBufferShaderConstantBuffer(g_toonConstantBuffer));
        if (buffer == nullptr) {
            return false;
        }
        *buffer = parameters;
        UpdateShaderConstantBuffer(g_toonConstantBuffer);
        g_lastToonParameters = parameters;
        g_hasLastToonParameters = true;
    }
    SetShaderConstantBuffer(g_toonConstantBuffer, DX_SHADERTYPE_VERTEX, 4);
    SetShaderConstantBuffer(g_toonConstantBuffer, DX_SHADERTYPE_PIXEL, 4);
    SetUseVertexShader(g_toonVertexShaders[category]);
    SetUsePixelShader(g_toonPixelShader);
    MV1SetUseOrigShader(TRUE);
    return true;
}

void EndToonShader()
{
    MV1SetUseOrigShader(FALSE);
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
    // 後続の描画が影・ライティングを受ける状態へ必ず戻す。
    SetReceiverEnabled(true);
}

} // namespace

namespace {

/// @brief ソフトシャドウ用定数。shaders/soft_shadow_depth_ps.hlsl と
///        shaders/soft_shadow_receiver_ps.hlsl の register(b5) と
///        並びを合わせる。トゥーン用 b4 と重ならないよう b5 に置く。
struct SoftShadowParameters {
    float rightX;
    float rightY;
    float rightZ;
    float halfArea;
    float upX;
    float upY;
    float upZ;
    float depthHalf;
    float forwardX;
    float forwardY;
    float forwardZ;
    float texelSize;
    float centerX;
    float centerY;
    float centerZ;
    float radiusTexels;
    float sampleCount;
    float darkness;
    float biasTexels;
    float useAlphaTexture;
    float alpha;
    float fogStart;
    float fogEnd;
    float resolution;
    float cameraX;
    float cameraY;
    float cameraZ;
    float reserved;
};

/// @brief 頂点シェーダー。0はステージ用、1〜3はモデル用
///        （剛体・4ボーン・8ボーン）。
int g_softVertexShaders[4] = {-1, -1, -1, -1};
int g_softDepthPixelShader = -1;
int g_softReceiverPixelShader = -1;
int g_softConstantBuffer = -1;
bool g_softShaderLoadTried = false;
bool g_softLoggedFallback = false;
bool g_softLoggedMixedModel = false;
int g_softDepthTextureHandle = -1;
int g_softDepthResolution = 0;
bool g_softDepthTextureFailed = false;
bool g_softShadowActive = false;
bool g_inSoftDepthPass = false;
SoftShadowParameters g_softParameters{};
SoftShadowParameters g_lastSoftParameters{};
bool g_hasLastSoftParameters = false;
std::vector<VERTEX3DSHADER> g_softConvertedVertices;

void LoadSoftShadowShaders()
{
    if (g_softShaderLoadTried) {
        return;
    }
    g_softShaderLoadTried = true;
    // コンパイル済みバイナリが無い環境では読み込みが失敗し、
    // 従来シャドウマップへ戻る。エディタ「Lights」→
    // 「影と点光源」から fxc でコンパイルできる。
    g_softVertexShaders[0] =
        LoadVertexShader("shaders/soft_shadow_vs_polygon.vso");
    g_softVertexShaders[1] =
        LoadVertexShader("shaders/soft_shadow_vs_rigid.vso");
    g_softVertexShaders[2] =
        LoadVertexShader("shaders/soft_shadow_vs_skin4.vso");
    g_softVertexShaders[3] =
        LoadVertexShader("shaders/soft_shadow_vs_skin8.vso");
    g_softDepthPixelShader =
        LoadPixelShader("shaders/soft_shadow_depth_ps.pso");
    g_softReceiverPixelShader =
        LoadPixelShader("shaders/soft_shadow_receiver_ps.pso");
    if (g_softDepthPixelShader != -1 &&
        g_softReceiverPixelShader != -1) {
        g_softConstantBuffer =
            CreateShaderConstantBuffer(sizeof(SoftShadowParameters));
    }
}

bool IsSoftShadowShaderReady()
{
    LoadSoftShadowShaders();
    const bool isReady = g_softVertexShaders[0] != -1 &&
                         g_softDepthPixelShader != -1 &&
                         g_softReceiverPixelShader != -1 &&
                         g_softConstantBuffer != -1;
    if (!isReady && !g_softLoggedFallback) {
        g_softLoggedFallback = true;
        DebugLog::Write(
            "SoftShadow: シェーダーを読み込めないため"
            "従来シャドウマップで進みます\n");
    }
    return isReady;
}

/// @brief 深度テクスチャを用意する。浮動小数点の描画先にし、
///        深度の精度を保つ。解像度はメモリを守るため2048まで。
bool EnsureSoftDepthTexture(int resolution)
{
    resolution = std::min(resolution, 2048);
    if (g_softDepthTextureHandle != -1 &&
        resolution != g_softDepthResolution) {
        DeleteGraph(g_softDepthTextureHandle);
        g_softDepthTextureHandle = -1;
        g_softDepthTextureFailed = false;
    }
    if (g_softDepthTextureHandle != -1) {
        return true;
    }
    if (g_softDepthTextureFailed) {
        return false;
    }
    SetCreateDrawValidGraphMultiSample(0, 0);
    SetDrawValidFloatTypeGraphCreateFlag(TRUE);
    g_softDepthTextureHandle = MakeScreen(resolution, resolution, FALSE);
    SetDrawValidFloatTypeGraphCreateFlag(FALSE);
    if (g_softDepthTextureHandle == -1) {
        g_softDepthTextureFailed = true;
        DebugLog::Write(
            "SoftShadow: 深度テクスチャ作成に失敗したため"
            "従来シャドウマップで進みます\n");
        return false;
    }
    g_softDepthResolution = resolution;
    return true;
}

/// @brief 定数をシェーダーへ渡す。変わっていない場合は送り直さない。
bool UploadSoftShadowParameters()
{
    if (!g_hasLastSoftParameters ||
        std::memcmp(&g_softParameters, &g_lastSoftParameters,
                    sizeof(g_softParameters)) != 0) {
        auto* buffer = static_cast<SoftShadowParameters*>(
            GetBufferShaderConstantBuffer(g_softConstantBuffer));
        if (buffer == nullptr) {
            return false;
        }
        *buffer = g_softParameters;
        UpdateShaderConstantBuffer(g_softConstantBuffer);
        g_lastSoftParameters = g_softParameters;
        g_hasLastSoftParameters = true;
    }
    SetShaderConstantBuffer(g_softConstantBuffer, DX_SHADERTYPE_PIXEL, 5);
    return true;
}

/// @brief PCFサンプル数を4／9／16／25へ丸め、品質で上限を付ける。
int SoftShadowSampleCount(const TuningValues& tuning)
{
    const int requested = tuning.lights.softShadowSampleCount;
    int snapped = requested <= 4 ? 4
                  : requested <= 9 ? 9
                  : requested <= 16 ? 16
                                    : 25;
    const int qualityCap = tuning.shader.quality <= 0 ? 4
                           : tuning.shader.quality == 1 ? 16
                                                        : 25;
    snapped = std::min(snapped, qualityCap);
    // 半径0では全サンプルが同じ点になるため1回で済ませる。
    if (tuning.lights.softShadowRadiusTexels < 0.01f) {
        snapped = 1;
    }
    return snapped;
}

bool TryBeginSoftShadowPass(const TuningValues& tuning,
                            const VECTOR& focusPosition)
{
    const LightsTuning& lights = tuning.lights;
    if (!lights.softShadowEnabled || !IsSoftShadowShaderReady()) {
        return false;
    }
    const int resolution = NormalizeResolution(lights.shadowResolution);
    if (!EnsureSoftDepthTexture(resolution)) {
        return false;
    }

    const VECTOR toLight = DirectionToLight(lights);
    const VECTOR forward = VScale(toLight, -1.0f);
    const VECTOR upHint = std::abs(forward.y) > 0.95f
                              ? VGet(0.0f, 0.0f, 1.0f)
                              : VGet(0.0f, 1.0f, 0.0f);
    const VECTOR right = VNorm(VCross(upHint, forward));
    const VECTOR up = VCross(forward, right);
    const float halfArea =
        std::clamp(lights.shadowAreaSize, 16.0f, 90.0f) * 0.5f;
    const float texelSize =
        (halfArea * 2.0f) / static_cast<float>(g_softDepthResolution);
    // 中心を光源空間のテクセル単位へそろえ、移動のたびに
    // 影の境界が跳んで点滅して見えるのを防ぐ。
    VECTOR center = VGet(
        std::clamp(focusPosition.x, -34.0f, 34.0f), 0.0f,
        std::clamp(focusPosition.z, -34.0f, 34.0f));
    const auto snapToTexel = [&center, texelSize](const VECTOR& axis) {
        const float distance = VDot(center, axis);
        const float snapped = std::floor(distance / texelSize) * texelSize;
        center = VAdd(center, VScale(axis, snapped - distance));
    };
    snapToTexel(right);
    snapToTexel(up);
    const float depthHalf = halfArea * 1.6f + 30.0f;

    g_softParameters = SoftShadowParameters{};
    g_softParameters.rightX = right.x;
    g_softParameters.rightY = right.y;
    g_softParameters.rightZ = right.z;
    g_softParameters.halfArea = halfArea;
    g_softParameters.upX = up.x;
    g_softParameters.upY = up.y;
    g_softParameters.upZ = up.z;
    g_softParameters.depthHalf = depthHalf;
    g_softParameters.forwardX = forward.x;
    g_softParameters.forwardY = forward.y;
    g_softParameters.forwardZ = forward.z;
    g_softParameters.texelSize = texelSize;
    g_softParameters.centerX = center.x;
    g_softParameters.centerY = center.y;
    g_softParameters.centerZ = center.z;
    g_softParameters.radiusTexels =
        std::clamp(lights.softShadowRadiusTexels, 0.0f, 4.0f);
    g_softParameters.sampleCount =
        static_cast<float>(SoftShadowSampleCount(tuning));
    g_softParameters.darkness =
        std::clamp(lights.softShadowDarkness, 0.0f, 0.9f);
    g_softParameters.biasTexels =
        std::clamp(lights.softShadowBiasTexels, 0.0f, 4.0f);
    g_softParameters.useAlphaTexture = 0.0f;
    g_softParameters.alpha = 1.0f;
    g_softParameters.fogStart = tuning.arena.fogStart;
    g_softParameters.fogEnd =
        std::max(tuning.arena.fogEnd, tuning.arena.fogStart + 1.0f);
    g_softParameters.resolution =
        static_cast<float>(g_softDepthResolution);
    g_softParameters.cameraX = focusPosition.x;
    g_softParameters.cameraY = focusPosition.y;
    g_softParameters.cameraZ = focusPosition.z;
    if (!UploadSoftShadowParameters()) {
        return false;
    }

    if (SetDrawScreen(g_softDepthTextureHandle) != 0) {
        return false;
    }
    // 深度の初期値は最遠（1）。背景色は元へ戻す。
    SetBackgroundColor(255, 255, 255);
    ClearDrawScreen();
    SetBackgroundColor(0, 0, 0);
    // 光源位置から影範囲を見る正射影カメラ。
    SetCameraNearFar(0.1f, depthHalf * 2.0f);
    // 深度テクスチャは正方形なので、垂直範囲と水平範囲は等しい。
    SetupCamera_Ortho(halfArea * 2.0f);
    SetCameraPositionAndTargetAndUpVec(
        VAdd(center, VScale(toLight, depthHalf)), center, up);
    SetFogEnable(FALSE);
    SetUseLighting(FALSE);
    SetUseShadowMap(0, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetUseBackCulling(FALSE);
    g_softShadowActive = true;
    g_inSoftDepthPass = true;
    return true;
}

void EndSoftShadowPass()
{
    MV1SetUseOrigShader(FALSE);
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
    SetUseTextureToShader(0, -1);
    SetUseTextureToShader(1, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    // 描画先とカメラは呼び出し側が戻す（従来方式と同じ約束）。
    g_inSoftDepthPass = false;
}

bool SoftShadowIsActive()
{
    return g_softShadowActive;
}

bool SoftShadowInDepthPass()
{
    return g_inSoftDepthPass;
}

void ResetSoftShadowFrameState()
{
    g_softShadowActive = false;
    g_inSoftDepthPass = false;
}

void ReleaseSoftShadowResources()
{
    ResetSoftShadowFrameState();
    for (int& handle : g_softVertexShaders) {
        if (handle != -1) {
            DeleteShader(handle);
            handle = -1;
        }
    }
    if (g_softDepthPixelShader != -1) {
        DeleteShader(g_softDepthPixelShader);
        g_softDepthPixelShader = -1;
    }
    if (g_softReceiverPixelShader != -1) {
        DeleteShader(g_softReceiverPixelShader);
        g_softReceiverPixelShader = -1;
    }
    if (g_softConstantBuffer != -1) {
        DeleteShaderConstantBuffer(g_softConstantBuffer);
        g_softConstantBuffer = -1;
    }
    if (g_softDepthTextureHandle != -1) {
        DeleteGraph(g_softDepthTextureHandle);
        g_softDepthTextureHandle = -1;
        g_softDepthResolution = 0;
    }
    g_softDepthTextureFailed = false;
    g_softShaderLoadTried = false;
    g_hasLastSoftParameters = false;
}

/// @brief VERTEX3D をシェーダー用頂点へ変換して描く。
/// @details 大量のポリゴンを1回で送ると内部バッファ上限を超える
///          ことがあるため、従来描画と同じ大きさへ分割する。
void DrawSoftShadowGeometry(const VERTEX3D* vertices, int triangleCount,
                            int pixelShaderHandle)
{
    constexpr int kMaxTrianglesPerDraw = 4096;
    for (int offset = 0; offset < triangleCount;
         offset += kMaxTrianglesPerDraw) {
        const int chunkTriangles =
            std::min(triangleCount - offset, kMaxTrianglesPerDraw);
        const int chunkVertices = chunkTriangles * 3;
        g_softConvertedVertices.resize(
            static_cast<size_t>(chunkVertices));
        for (int index = 0; index < chunkVertices; ++index) {
            const VERTEX3D& source =
                vertices[static_cast<size_t>(offset * 3 + index)];
            VERTEX3DSHADER& destination =
                g_softConvertedVertices[static_cast<size_t>(index)];
            destination = VERTEX3DSHADER{};
            destination.pos = source.pos;
            destination.norm = source.norm;
            destination.dif = source.dif;
            destination.spc = source.spc;
            destination.uv.x = source.u;
            destination.uv.y = source.v;
            destination.suv.x = source.su;
            destination.suv.y = source.sv;
        }
        SetUseVertexShader(g_softVertexShaders[0]);
        SetUsePixelShader(pixelShaderHandle);
        DrawPolygon3DToShader(g_softConvertedVertices.data(),
                              chunkTriangles);
    }
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
}

} // namespace

bool IsSoftShadowActive()
{
    return g_softShadowActive;
}

bool IsInSoftShadowDepthPass()
{
    return g_inSoftDepthPass;
}

void DrawSoftShadowCasterGeometry(const VERTEX3D* vertices,
                                  int triangleCount)
{
    if (!g_inSoftDepthPass || vertices == nullptr ||
        triangleCount <= 0) {
        return;
    }
    g_softParameters.useAlphaTexture = 0.0f;
    if (!UploadSoftShadowParameters()) {
        return;
    }
    SetUseTextureToShader(0, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    DrawSoftShadowGeometry(vertices, triangleCount,
                           g_softDepthPixelShader);
}

void DrawShadowCasterModel(int modelHandle)
{
    if (VolumetricInDepthPass()) {
        // カメラ深度パスでは色ではなく実距離を書く。
        DrawVolumetricCasterModel(modelHandle);
        return;
    }
    if (!g_inSoftDepthPass) {
        MV1DrawModel(modelHandle);
        return;
    }
    if (modelHandle == -1) {
        return;
    }
    const int category = ToonVertexCategory(modelHandle);
    if (category < 0 || category > 2 ||
        g_softVertexShaders[category + 1] == -1) {
        // 頂点形式が混在するモデルは1つの頂点シェーダーで
        // 描けない。色を深度へ書くと影が壊れるため、
        // このモデルは影を落とさない。
        if (!g_softLoggedMixedModel) {
            g_softLoggedMixedModel = true;
            DebugLog::Write(
                "SoftShadow: 頂点形式が混在するモデルは"
                "影を落としません\n");
        }
        return;
    }
    g_softParameters.useAlphaTexture = 1.0f;
    if (!UploadSoftShadowParameters()) {
        return;
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetUseVertexShader(g_softVertexShaders[category + 1]);
    SetUsePixelShader(g_softDepthPixelShader);
    MV1SetUseOrigShader(TRUE);
    MV1DrawModel(modelHandle);
    MV1SetUseOrigShader(FALSE);
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
    SetUseTextureToShader(0, -1);
}

void DrawSoftShadowOverlayGeometry(const VERTEX3D* vertices,
                                   int triangleCount)
{
    if (!g_softShadowActive || g_inSoftDepthPass ||
        vertices == nullptr || triangleCount <= 0) {
        return;
    }
    const VECTOR cameraPosition = GetCameraPosition();
    g_softParameters.useAlphaTexture = 0.0f;
    g_softParameters.alpha = 1.0f;
    g_softParameters.cameraX = cameraPosition.x;
    g_softParameters.cameraY = cameraPosition.y;
    g_softParameters.cameraZ = cameraPosition.z;
    if (!UploadSoftShadowParameters()) {
        return;
    }
    // 本体と同じ深度で重ねる。深度は書かず、後続の描画を
    // 切り抜かない。材質面の重ね描きと同じく、等しい深度は通る。
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(FALSE);
    SetFogEnable(FALSE);
    SetDrawBlendMode(DX_BLENDMODE_MUL, 255);
    SetUseTextureToShader(0, -1);
    SetUseTextureToShader(1, g_softDepthTextureHandle);
    DrawSoftShadowGeometry(vertices, triangleCount,
                           g_softReceiverPixelShader);
    SetUseTextureToShader(1, -1);
    // 呼び出し側（ステージ描画）の状態へ戻す。
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 255);
    SetWriteZBuffer3D(TRUE);
    SetFogEnable(TRUE);
}

void DrawSoftShadowOverlayModel(int modelHandle, int alpha)
{
    if (!g_softShadowActive || g_inSoftDepthPass ||
        modelHandle == -1 || alpha <= 0) {
        return;
    }
    const int category = ToonVertexCategory(modelHandle);
    if (category < 0 || category > 2 ||
        g_softVertexShaders[category + 1] == -1) {
        return;
    }
    const VECTOR cameraPosition = GetCameraPosition();
    g_softParameters.useAlphaTexture = 1.0f;
    g_softParameters.alpha = std::clamp(alpha, 0, 255) / 255.0f;
    g_softParameters.cameraX = cameraPosition.x;
    g_softParameters.cameraY = cameraPosition.y;
    g_softParameters.cameraZ = cameraPosition.z;
    if (!UploadSoftShadowParameters()) {
        return;
    }
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(FALSE);
    SetFogEnable(FALSE);
    SetDrawBlendMode(DX_BLENDMODE_MUL, 255);
    SetUseTextureToShader(1, g_softDepthTextureHandle);
    SetUseVertexShader(g_softVertexShaders[category + 1]);
    SetUsePixelShader(g_softReceiverPixelShader);
    MV1SetUseOrigShader(TRUE);
    MV1DrawModel(modelHandle);
    MV1SetUseOrigShader(FALSE);
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
    SetUseTextureToShader(0, -1);
    SetUseTextureToShader(1, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetWriteZBuffer3D(TRUE);
    // 後続のモデル・演出描画が影・ライティングを受ける状態へ戻す。
    SetReceiverEnabled(true);
}

namespace {

/// @brief 反射用定数。shaders/reflection_ps.hlsl の register(b6) と
///        並びを合わせる。トゥーン用 b4、ソフトシャドウ用 b5 と
///        重ならないよう b6 に置く。
struct ReflectionParameters {
    float mirrorRightX;
    float mirrorRightY;
    float mirrorRightZ;
    float projectionScaleX;
    float mirrorUpX;
    float mirrorUpY;
    float mirrorUpZ;
    float projectionScaleY;
    float mirrorForwardX;
    float mirrorForwardY;
    float mirrorForwardZ;
    float projectionCenterU;
    float mirrorCameraX;
    float mirrorCameraY;
    float mirrorCameraZ;
    float projectionCenterV;
    float realCameraX;
    float realCameraY;
    float realCameraZ;
    float strength;
    float roughness;
    float mode; ///< 0=床の平面反射、1=金属の環境反射。
    float alpha;
    float useAlphaTexture;
    float texelWidth;
    float texelHeight;
    float sampleCount;
    float fogEnd;
};

/// @brief 頂点シェーダー。0はステージ用、1〜3はモデル用
///        （剛体・4ボーン・8ボーン）。
int g_reflectionVertexShaders[4] = {-1, -1, -1, -1};
int g_reflectionPixelShader = -1;
int g_reflectionConstantBuffer = -1;
bool g_reflectionShaderLoadTried = false;
bool g_reflectionLoggedFallback = false;
bool g_reflectionLoggedMixedModel = false;
int g_reflectionTextureHandle = -1;
int g_reflectionTextureWidth = 0;
int g_reflectionTextureHeight = 0;
bool g_reflectionTextureFailed = false;
bool g_inReflectionPass = false;
bool g_reflectionReady = false;
ReflectionParameters g_reflectionParameters{};
ReflectionParameters g_lastReflectionParameters{};
bool g_hasLastReflectionParameters = false;
float g_reflectionFloorStrength = 0.0f;
float g_reflectionMetalStrength = 0.0f;
float g_reflectionBaseRoughness = 0.0f;
std::vector<VERTEX3DSHADER> g_reflectionConvertedVertices;

void LoadReflectionShaders()
{
    if (g_reflectionShaderLoadTried) {
        return;
    }
    g_reflectionShaderLoadTried = true;
    // コンパイル済みバイナリが無い環境では読み込みが失敗し、
    // 従来表示へ戻る。エディタ「Lights」→「反射」から
    // fxc でコンパイルできる。
    g_reflectionVertexShaders[0] =
        LoadVertexShader("shaders/reflection_vs_polygon.vso");
    g_reflectionVertexShaders[1] =
        LoadVertexShader("shaders/reflection_vs_rigid.vso");
    g_reflectionVertexShaders[2] =
        LoadVertexShader("shaders/reflection_vs_skin4.vso");
    g_reflectionVertexShaders[3] =
        LoadVertexShader("shaders/reflection_vs_skin8.vso");
    g_reflectionPixelShader =
        LoadPixelShader("shaders/reflection_ps.pso");
    if (g_reflectionPixelShader != -1) {
        g_reflectionConstantBuffer =
            CreateShaderConstantBuffer(sizeof(ReflectionParameters));
    }
}

bool IsReflectionShaderReady()
{
    LoadReflectionShaders();
    const bool isReady = g_reflectionVertexShaders[0] != -1 &&
                         g_reflectionPixelShader != -1 &&
                         g_reflectionConstantBuffer != -1;
    if (!isReady && !g_reflectionLoggedFallback) {
        g_reflectionLoggedFallback = true;
        DebugLog::Write(
            "Reflection: シェーダーを読み込めないため"
            "従来表示で進みます\n");
    }
    return isReady;
}

/// @brief 反射テクスチャを用意する。解像度が変わったら作り直す。
bool EnsureReflectionTexture(int width, int height)
{
    if (g_reflectionTextureHandle != -1 &&
        (width != g_reflectionTextureWidth ||
         height != g_reflectionTextureHeight)) {
        DeleteGraph(g_reflectionTextureHandle);
        g_reflectionTextureHandle = -1;
        g_reflectionTextureFailed = false;
    }
    if (g_reflectionTextureHandle != -1) {
        return true;
    }
    if (g_reflectionTextureFailed) {
        return false;
    }
    SetCreateDrawValidGraphMultiSample(0, 0);
    SetDrawValidFloatTypeGraphCreateFlag(FALSE);
    g_reflectionTextureHandle = MakeScreen(width, height, FALSE);
    if (g_reflectionTextureHandle == -1) {
        g_reflectionTextureFailed = true;
        DebugLog::Write(
            "Reflection: 反射テクスチャ作成に失敗したため"
            "従来表示で進みます\n");
        return false;
    }
    g_reflectionTextureWidth = width;
    g_reflectionTextureHeight = height;
    return true;
}

/// @brief 定数をシェーダーへ渡す。変わっていない場合は送り直さない。
bool UploadReflectionParameters()
{
    if (!g_hasLastReflectionParameters ||
        std::memcmp(&g_reflectionParameters,
                    &g_lastReflectionParameters,
                    sizeof(g_reflectionParameters)) != 0) {
        auto* buffer = static_cast<ReflectionParameters*>(
            GetBufferShaderConstantBuffer(g_reflectionConstantBuffer));
        if (buffer == nullptr) {
            return false;
        }
        *buffer = g_reflectionParameters;
        UpdateShaderConstantBuffer(g_reflectionConstantBuffer);
        g_lastReflectionParameters = g_reflectionParameters;
        g_hasLastReflectionParameters = true;
    }
    SetShaderConstantBuffer(g_reflectionConstantBuffer,
                            DX_SHADERTYPE_PIXEL, 6);
    return true;
}

void ReleaseReflectionResources()
{
    g_inReflectionPass = false;
    g_reflectionReady = false;
    for (int& handle : g_reflectionVertexShaders) {
        if (handle != -1) {
            DeleteShader(handle);
            handle = -1;
        }
    }
    if (g_reflectionPixelShader != -1) {
        DeleteShader(g_reflectionPixelShader);
        g_reflectionPixelShader = -1;
    }
    if (g_reflectionConstantBuffer != -1) {
        DeleteShaderConstantBuffer(g_reflectionConstantBuffer);
        g_reflectionConstantBuffer = -1;
    }
    if (g_reflectionTextureHandle != -1) {
        DeleteGraph(g_reflectionTextureHandle);
        g_reflectionTextureHandle = -1;
        g_reflectionTextureWidth = 0;
        g_reflectionTextureHeight = 0;
    }
    g_reflectionTextureFailed = false;
    g_reflectionShaderLoadTried = false;
    g_hasLastReflectionParameters = false;
}

} // namespace

bool BeginReflectionPass(const TuningValues& tuning,
                         const VECTOR& cameraPosition,
                         const VECTOR& cameraTarget,
                         float fieldOfViewRadians)
{
    // 前フレームの反射を今フレームの物として使わない。
    g_reflectionReady = false;
    g_inReflectionPass = false;
    const LightsTuning& lights = tuning.lights;
    g_reflectionFloorStrength =
        std::clamp(lights.reflectionStrength, 0.0f, 1.5f) *
        std::clamp(tuning.arena.wetness, 0.0f, 1.0f);
    g_reflectionMetalStrength =
        std::clamp(lights.reflectionMetalStrength, 0.0f, 1.5f);
    g_reflectionBaseRoughness =
        std::clamp(lights.reflectionRoughness, 0.0f, 1.0f);
    if (!lights.reflectionEnabled ||
        (g_reflectionFloorStrength <= 0.01f &&
         g_reflectionMetalStrength <= 0.01f) ||
        !IsReflectionShaderReady()) {
        return false;
    }
    int screenWidth = 0;
    int screenHeight = 0;
    GetDrawScreenSize(&screenWidth, &screenHeight);
    if (screenWidth <= 0 || screenHeight <= 0) {
        return false;
    }
    // 解像度倍率はエディタ設定とシェーダー品質の両方で上限を付ける。
    // 反射は粗さでぼけるため、落としても破綻しにくい。
    const float qualityCap = tuning.shader.quality <= 0 ? 0.35f
                             : tuning.shader.quality == 1 ? 0.65f
                                                          : 1.0f;
    const float resolutionScale =
        std::min(std::clamp(lights.reflectionResolutionScale, 0.25f,
                            1.0f),
                 qualityCap);
    const int textureWidth = std::clamp(
        static_cast<int>(screenWidth * resolutionScale), 64, 1920);
    const int textureHeight = std::clamp(
        static_cast<int>(screenHeight * resolutionScale), 64, 1080);
    if (!EnsureReflectionTexture(textureWidth, textureHeight)) {
        return false;
    }

    // 本カメラの基底を求め、床面 y=0 で鏡像化する。鏡像カメラは
    // 床の下から上向きにシーンを見るため、反射した光線が当たる物が
    // そのまま反射テクスチャへ映る。
    VECTOR forward = VSub(cameraTarget, cameraPosition);
    const float forwardLength = VSize(forward);
    if (forwardLength <= 0.0001f ||
        !std::isfinite(fieldOfViewRadians)) {
        return false;
    }
    forward = VScale(forward, 1.0f / forwardLength);
    const VECTOR upHint = std::abs(forward.y) > 0.95f
                              ? VGet(0.0f, 0.0f, 1.0f)
                              : VGet(0.0f, 1.0f, 0.0f);
    const VECTOR right = VNorm(VCross(upHint, forward));
    const VECTOR up = VCross(forward, right);
    const VECTOR mirrorCamera =
        VGet(cameraPosition.x, -cameraPosition.y, cameraPosition.z);
    const VECTOR mirrorTarget =
        VGet(cameraTarget.x, -cameraTarget.y, cameraTarget.z);
    const VECTOR mirrorForward =
        VGet(forward.x, -forward.y, forward.z);
    const VECTOR mirrorRight = VGet(right.x, -right.y, right.z);
    // 鏡像化で左右が反転しないよう、上方向は鏡像化した上方向の
    // 逆向きにする。これで投影サンプリングの左右が一致する。
    const VECTOR mirrorUp = VGet(-up.x, up.y, -up.z);

    if (SetDrawScreen(g_reflectionTextureHandle) != 0) {
        return false;
    }
    // 反射の背景は霧の色にし、遠景が浮かないようにする。
    SetBackgroundColor(tuning.arena.fogColor.red,
                       tuning.arena.fogColor.green,
                       tuning.arena.fogColor.blue);
    ClearDrawScreen();
    SetBackgroundColor(5, 8, 18);
    SetCameraNearFar(0.1f, 600.0f);
    SetupCamera_Perspective(
        std::clamp(fieldOfViewRadians, 0.2f, 2.4f));
    SetCameraPositionAndTargetAndUpVec(mirrorCamera, mirrorTarget,
                                       mirrorUp);
    // 投影倍率と中心は、鏡像カメラで実際に投影して測る。画角が
    // 縦横どちら基準かや画面中心のずれに依存しないためである。
    const VECTOR centerPoint =
        VAdd(mirrorCamera, VScale(mirrorForward, 10.0f));
    const VECTOR rightPoint =
        VAdd(centerPoint, VScale(mirrorRight, 10.0f));
    const VECTOR upPoint = VAdd(centerPoint, VScale(mirrorUp, 10.0f));
    const VECTOR centerScreen = ConvWorldPosToScreenPos(centerPoint);
    const VECTOR rightScreen = ConvWorldPosToScreenPos(rightPoint);
    const VECTOR upScreen = ConvWorldPosToScreenPos(upPoint);
    const float centerU =
        centerScreen.x / static_cast<float>(textureWidth);
    const float centerV =
        centerScreen.y / static_cast<float>(textureHeight);
    const float scaleX =
        2.0f * (rightScreen.x / static_cast<float>(textureWidth) -
                centerU);
    const float scaleY =
        2.0f * (centerV -
                upScreen.y / static_cast<float>(textureHeight));
    if (!std::isfinite(scaleX) || !std::isfinite(scaleY) ||
        scaleX <= 0.1f || scaleX >= 10.0f || scaleY <= 0.1f ||
        scaleY >= 10.0f) {
        // 描画先は呼び出し側が戻す約束のため、ここでは触らない。
        return false;
    }

    g_reflectionParameters = ReflectionParameters{};
    g_reflectionParameters.mirrorRightX = mirrorRight.x;
    g_reflectionParameters.mirrorRightY = mirrorRight.y;
    g_reflectionParameters.mirrorRightZ = mirrorRight.z;
    g_reflectionParameters.projectionScaleX = scaleX;
    g_reflectionParameters.mirrorUpX = mirrorUp.x;
    g_reflectionParameters.mirrorUpY = mirrorUp.y;
    g_reflectionParameters.mirrorUpZ = mirrorUp.z;
    g_reflectionParameters.projectionScaleY = scaleY;
    g_reflectionParameters.mirrorForwardX = mirrorForward.x;
    g_reflectionParameters.mirrorForwardY = mirrorForward.y;
    g_reflectionParameters.mirrorForwardZ = mirrorForward.z;
    g_reflectionParameters.projectionCenterU = centerU;
    g_reflectionParameters.mirrorCameraX = mirrorCamera.x;
    g_reflectionParameters.mirrorCameraY = mirrorCamera.y;
    g_reflectionParameters.mirrorCameraZ = mirrorCamera.z;
    g_reflectionParameters.projectionCenterV = centerV;
    g_reflectionParameters.realCameraX = cameraPosition.x;
    g_reflectionParameters.realCameraY = cameraPosition.y;
    g_reflectionParameters.realCameraZ = cameraPosition.z;
    g_reflectionParameters.texelWidth =
        1.0f / static_cast<float>(textureWidth);
    g_reflectionParameters.texelHeight =
        1.0f / static_cast<float>(textureHeight);
    g_reflectionParameters.sampleCount =
        tuning.shader.quality <= 0 ? 4.0f
        : tuning.shader.quality == 1 ? 9.0f
                                     : 13.0f;
    g_reflectionParameters.fogEnd =
        std::max(tuning.arena.fogEnd, tuning.arena.fogStart + 1.0f);

    SetFogEnable(FALSE);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    // 床の下から見るため、面の裏側も描く。床自体は呼び出し側の
    // ステージ描画で除くため、視界を塞ぐことはない。
    SetUseBackCulling(FALSE);
    SetDrawBright(255, 255, 255);
    SetReceiverEnabled(false);
    g_inReflectionPass = true;
    return true;
}

void EndReflectionPass()
{
    MV1SetUseOrigShader(FALSE);
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
    SetUseTextureToShader(0, -1);
    SetUseTextureToShader(1, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetFogEnable(FALSE);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetUseBackCulling(TRUE);
    SetDrawBright(255, 255, 255);
    SetReceiverEnabled(false);
    // 描画先とカメラは呼び出し側が戻す（影パスと同じ約束）。
    g_inReflectionPass = false;
    g_reflectionReady = g_reflectionTextureHandle != -1;
}

bool IsInReflectionPass()
{
    return g_inReflectionPass;
}

bool IsReflectionReady()
{
    return g_reflectionReady && !g_inReflectionPass;
}

void InvalidateReflection()
{
    g_reflectionReady = false;
}

void DrawReflectionOverlayGeometry(const VERTEX3D* vertices,
                                   int triangleCount, bool isMetal,
                                   float strengthScale,
                                   float roughnessScale)
{
    if (!IsReflectionReady() || vertices == nullptr ||
        triangleCount <= 0) {
        return;
    }
    const float strength =
        (isMetal ? g_reflectionMetalStrength
                 : g_reflectionFloorStrength) *
        std::clamp(strengthScale, 0.0f, 2.0f);
    if (strength <= 0.005f) {
        return;
    }
    g_reflectionParameters.strength = std::min(strength, 1.0f);
    g_reflectionParameters.roughness = std::clamp(
        g_reflectionBaseRoughness *
            std::clamp(roughnessScale, 0.0f, 3.0f),
        0.0f, 1.0f);
    g_reflectionParameters.mode = isMetal ? 1.0f : 0.0f;
    g_reflectionParameters.alpha = 1.0f;
    g_reflectionParameters.useAlphaTexture = 0.0f;
    if (!UploadReflectionParameters()) {
        return;
    }
    // 本体と同じ深度で重ねる。深度は書かず、後続の描画を
    // 切り抜かない。
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(FALSE);
    SetFogEnable(FALSE);
    SetUseBackCulling(FALSE);
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 255);
    SetUseTextureToShader(0, -1);
    SetUseTextureToShader(1, g_reflectionTextureHandle);
    constexpr int kMaxTrianglesPerDraw = 4096;
    for (int offset = 0; offset < triangleCount;
         offset += kMaxTrianglesPerDraw) {
        const int chunkTriangles =
            std::min(triangleCount - offset, kMaxTrianglesPerDraw);
        const int chunkVertices = chunkTriangles * 3;
        g_reflectionConvertedVertices.resize(
            static_cast<size_t>(chunkVertices));
        for (int index = 0; index < chunkVertices; ++index) {
            const VERTEX3D& source =
                vertices[static_cast<size_t>(offset * 3 + index)];
            VERTEX3DSHADER& destination =
                g_reflectionConvertedVertices[
                    static_cast<size_t>(index)];
            destination = VERTEX3DSHADER{};
            destination.pos = source.pos;
            destination.norm = source.norm;
            destination.dif = source.dif;
            destination.spc = source.spc;
            destination.uv.x = source.u;
            destination.uv.y = source.v;
            destination.suv.x = source.su;
            destination.suv.y = source.sv;
        }
        SetUseVertexShader(g_reflectionVertexShaders[0]);
        SetUsePixelShader(g_reflectionPixelShader);
        DrawPolygon3DToShader(g_reflectionConvertedVertices.data(),
                              chunkTriangles);
    }
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
    SetUseTextureToShader(1, -1);
    // 呼び出し側が次の描画に合わせて設定し直す状態へ戻す。
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetWriteZBuffer3D(TRUE);
    SetUseBackCulling(TRUE);
}

void DrawReflectionOverlayModel(int modelHandle, int alpha)
{
    if (!IsReflectionReady() || modelHandle == -1 || alpha <= 0 ||
        g_reflectionMetalStrength <= 0.005f) {
        return;
    }
    const int category = ToonVertexCategory(modelHandle);
    if (category < 0 || category > 2 ||
        g_reflectionVertexShaders[category + 1] == -1) {
        // 頂点形式が混在するモデルは1つの頂点シェーダーで
        // 描けないため、環境反射を重ねない。
        if (!g_reflectionLoggedMixedModel) {
            g_reflectionLoggedMixedModel = true;
            DebugLog::Write(
                "Reflection: 頂点形式が混在するモデルには"
                "環境反射を重ねません\n");
        }
        return;
    }
    g_reflectionParameters.strength =
        std::min(g_reflectionMetalStrength, 1.0f);
    g_reflectionParameters.roughness =
        std::clamp(g_reflectionBaseRoughness * 0.6f, 0.0f, 1.0f);
    g_reflectionParameters.mode = 1.0f;
    g_reflectionParameters.alpha =
        std::clamp(alpha, 0, 255) / 255.0f;
    g_reflectionParameters.useAlphaTexture = 1.0f;
    if (!UploadReflectionParameters()) {
        return;
    }
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(FALSE);
    SetFogEnable(FALSE);
    SetUseBackCulling(FALSE);
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 255);
    SetUseTextureToShader(1, g_reflectionTextureHandle);
    SetUseVertexShader(g_reflectionVertexShaders[category + 1]);
    SetUsePixelShader(g_reflectionPixelShader);
    MV1SetUseOrigShader(TRUE);
    MV1DrawModel(modelHandle);
    MV1SetUseOrigShader(FALSE);
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
    SetUseTextureToShader(0, -1);
    SetUseTextureToShader(1, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetWriteZBuffer3D(TRUE);
    SetUseBackCulling(TRUE);
}

namespace {

/// @brief ボリュメトリック用定数。shaders/volumetric_depth_ps.hlsl、
///        shaders/volumetric_raymarch_ps.hlsl、
///        shaders/volumetric_combine_ps.hlsl の register(b7) と
///        並びを合わせる。トゥーン b4、ソフトシャドウ b5、反射 b6 と
///        重ならないよう b7 に置く。
struct VolumetricParameters {
    float cameraX;
    float cameraY;
    float cameraZ;
    float maxDistance;
    float rightX;
    float rightY;
    float rightZ;
    float projectionScaleX;
    float upX;
    float upY;
    float upZ;
    float projectionScaleY;
    float forwardX;
    float forwardY;
    float forwardZ;
    float projectionCenterU;
    float projectionCenterV;
    float density;
    float scatteringStrength;
    float ambientStrength;
    float anisotropy;
    float heightScale;
    float stepCount;
    float shadowEnabled;
    float fogRed;
    float fogGreen;
    float fogBlue;
    float useAlphaTexture;
    float directionToLightX;
    float directionToLightY;
    float directionToLightZ;
    float directionalIntensity;
    float directionalRed;
    float directionalGreen;
    float directionalBlue;
    float combineMode; ///< 0=透過率の乗算、1=散乱光の加算。
    float pointPosition[20]; ///< 点光源5つの位置と有効距離。
    float pointColor[20];    ///< 点光源5つの色と強さ。
    float texelWidth;
    float texelHeight;
    float monochrome;
    float reserved;
};

/// @brief 頂点シェーダー。0はステージ用、1〜3はモデル用
///        （剛体・4ボーン・8ボーン）。
int g_volumetricVertexShaders[4] = {-1, -1, -1, -1};
int g_volumetricDepthPixelShader = -1;
int g_volumetricRaymarchPixelShader = -1;
int g_volumetricCombinePixelShader = -1;
int g_volumetricConstantBuffer = -1;
bool g_volumetricShaderLoadTried = false;
bool g_volumetricLoggedFallback = false;
bool g_volumetricLoggedMixedModel = false;
int g_volumetricDepthTextureHandle = -1;
int g_volumetricBufferHandle = -1;
int g_volumetricTextureWidth = 0;
int g_volumetricTextureHeight = 0;
bool g_volumetricTextureFailed = false;
bool g_inVolumetricDepthPass = false;
bool g_volumetricReady = false;
bool g_volumetricComposited = false;
float g_volumetricBaseDensity = 0.0f;
VolumetricParameters g_volumetricParameters{};
VolumetricParameters g_lastVolumetricParameters{};
bool g_hasLastVolumetricParameters = false;
std::vector<VERTEX3DSHADER> g_volumetricConvertedVertices;

void LoadVolumetricShaders()
{
    if (g_volumetricShaderLoadTried) {
        return;
    }
    g_volumetricShaderLoadTried = true;
    // コンパイル済みバイナリが無い環境では読み込みが失敗し、
    // 従来の距離霧へ戻る。エディタ「Lights」→「霧と光の滲み」
    // から fxc でコンパイルできる。
    g_volumetricVertexShaders[0] =
        LoadVertexShader("shaders/volumetric_vs_polygon.vso");
    g_volumetricVertexShaders[1] =
        LoadVertexShader("shaders/volumetric_vs_rigid.vso");
    g_volumetricVertexShaders[2] =
        LoadVertexShader("shaders/volumetric_vs_skin4.vso");
    g_volumetricVertexShaders[3] =
        LoadVertexShader("shaders/volumetric_vs_skin8.vso");
    g_volumetricDepthPixelShader =
        LoadPixelShader("shaders/volumetric_depth_ps.pso");
    g_volumetricRaymarchPixelShader =
        LoadPixelShader("shaders/volumetric_raymarch_ps.pso");
    g_volumetricCombinePixelShader =
        LoadPixelShader("shaders/volumetric_combine_ps.pso");
    if (g_volumetricDepthPixelShader != -1 &&
        g_volumetricRaymarchPixelShader != -1 &&
        g_volumetricCombinePixelShader != -1) {
        g_volumetricConstantBuffer =
            CreateShaderConstantBuffer(sizeof(VolumetricParameters));
    }
}

bool IsVolumetricShaderReady()
{
    LoadVolumetricShaders();
    const bool isReady = g_volumetricVertexShaders[0] != -1 &&
                         g_volumetricDepthPixelShader != -1 &&
                         g_volumetricRaymarchPixelShader != -1 &&
                         g_volumetricCombinePixelShader != -1 &&
                         g_volumetricConstantBuffer != -1;
    if (!isReady && !g_volumetricLoggedFallback) {
        g_volumetricLoggedFallback = true;
        DebugLog::Write(
            "Volumetric: シェーダーを読み込めないため"
            "従来の距離霧で進みます\n");
    }
    return isReady;
}

/// @brief カメラ深度と積分結果の描画先を用意する。
/// @details どちらも浮動小数点にし、距離と透過率の精度を保つ。
bool EnsureVolumetricTextures(int width, int height)
{
    if (g_volumetricDepthTextureHandle != -1 &&
        (width != g_volumetricTextureWidth ||
         height != g_volumetricTextureHeight)) {
        DeleteGraph(g_volumetricDepthTextureHandle);
        g_volumetricDepthTextureHandle = -1;
        if (g_volumetricBufferHandle != -1) {
            DeleteGraph(g_volumetricBufferHandle);
            g_volumetricBufferHandle = -1;
        }
        g_volumetricTextureFailed = false;
    }
    if (g_volumetricDepthTextureHandle != -1 &&
        g_volumetricBufferHandle != -1) {
        return true;
    }
    if (g_volumetricTextureFailed) {
        return false;
    }
    SetCreateDrawValidGraphMultiSample(0, 0);
    SetDrawValidFloatTypeGraphCreateFlag(TRUE);
    if (g_volumetricDepthTextureHandle == -1) {
        g_volumetricDepthTextureHandle = MakeScreen(width, height, FALSE);
    }
    if (g_volumetricBufferHandle == -1) {
        g_volumetricBufferHandle = MakeScreen(width, height, FALSE);
    }
    SetDrawValidFloatTypeGraphCreateFlag(FALSE);
    if (g_volumetricDepthTextureHandle == -1 ||
        g_volumetricBufferHandle == -1) {
        g_volumetricTextureFailed = true;
        DebugLog::Write(
            "Volumetric: 描画先作成に失敗したため"
            "従来の距離霧で進みます\n");
        return false;
    }
    g_volumetricTextureWidth = width;
    g_volumetricTextureHeight = height;
    return true;
}

/// @brief 定数をシェーダーへ渡す。変わっていない場合は送り直さない。
bool UploadVolumetricParameters()
{
    if (!g_hasLastVolumetricParameters ||
        std::memcmp(&g_volumetricParameters,
                    &g_lastVolumetricParameters,
                    sizeof(g_volumetricParameters)) != 0) {
        auto* buffer = static_cast<VolumetricParameters*>(
            GetBufferShaderConstantBuffer(g_volumetricConstantBuffer));
        if (buffer == nullptr) {
            return false;
        }
        *buffer = g_volumetricParameters;
        UpdateShaderConstantBuffer(g_volumetricConstantBuffer);
        g_lastVolumetricParameters = g_volumetricParameters;
        g_hasLastVolumetricParameters = true;
    }
    SetShaderConstantBuffer(g_volumetricConstantBuffer,
                            DX_SHADERTYPE_PIXEL, 7);
    return true;
}

void ReleaseVolumetricResources()
{
    g_inVolumetricDepthPass = false;
    g_volumetricReady = false;
    g_volumetricComposited = false;
    for (int& handle : g_volumetricVertexShaders) {
        if (handle != -1) {
            DeleteShader(handle);
            handle = -1;
        }
    }
    if (g_volumetricDepthPixelShader != -1) {
        DeleteShader(g_volumetricDepthPixelShader);
        g_volumetricDepthPixelShader = -1;
    }
    if (g_volumetricRaymarchPixelShader != -1) {
        DeleteShader(g_volumetricRaymarchPixelShader);
        g_volumetricRaymarchPixelShader = -1;
    }
    if (g_volumetricCombinePixelShader != -1) {
        DeleteShader(g_volumetricCombinePixelShader);
        g_volumetricCombinePixelShader = -1;
    }
    if (g_volumetricConstantBuffer != -1) {
        DeleteShaderConstantBuffer(g_volumetricConstantBuffer);
        g_volumetricConstantBuffer = -1;
    }
    if (g_volumetricDepthTextureHandle != -1) {
        DeleteGraph(g_volumetricDepthTextureHandle);
        g_volumetricDepthTextureHandle = -1;
    }
    if (g_volumetricBufferHandle != -1) {
        DeleteGraph(g_volumetricBufferHandle);
        g_volumetricBufferHandle = -1;
    }
    g_volumetricTextureWidth = 0;
    g_volumetricTextureHeight = 0;
    g_volumetricTextureFailed = false;
    g_volumetricShaderLoadTried = false;
    g_hasLastVolumetricParameters = false;
}

bool VolumetricInDepthPass()
{
    return g_inVolumetricDepthPass;
}

/// @brief モデル本体をカメラ深度へ描く。深度パス中だけ呼ぶ。
void DrawVolumetricCasterModel(int modelHandle)
{
    if (!g_inVolumetricDepthPass || modelHandle == -1) {
        return;
    }
    const int category = ToonVertexCategory(modelHandle);
    if (category < 0 || category > 2 ||
        g_volumetricVertexShaders[category + 1] == -1) {
        // 頂点形式が混在するモデルは1つの頂点シェーダーで
        // 描けない。色を深度へ書くと霧が壊れるため、
        // このモデルではレイを止めない。
        if (!g_volumetricLoggedMixedModel) {
            g_volumetricLoggedMixedModel = true;
            DebugLog::Write(
                "Volumetric: 頂点形式が混在するモデルは"
                "カメラ深度へ描きません\n");
        }
        return;
    }
    g_volumetricParameters.useAlphaTexture = 1.0f;
    if (!UploadVolumetricParameters()) {
        return;
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetUseVertexShader(g_volumetricVertexShaders[category + 1]);
    SetUsePixelShader(g_volumetricDepthPixelShader);
    MV1SetUseOrigShader(TRUE);
    MV1DrawModel(modelHandle);
    MV1SetUseOrigShader(FALSE);
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
    SetUseTextureToShader(0, -1);
}

} // namespace

bool BeginVolumetricDepthPass(const TuningValues& tuning,
                              const VECTOR& cameraPosition,
                              const VECTOR& cameraTarget,
                              float fieldOfViewRadians)
{
    // 前フレームの深度を今フレームの物として使わない。
    g_volumetricReady = false;
    g_volumetricComposited = false;
    g_inVolumetricDepthPass = false;
    const LightsTuning& lights = tuning.lights;
    g_volumetricBaseDensity =
        std::clamp(lights.volumetricDensity, 0.0f, 0.06f);
    if (!lights.volumetricEnabled ||
        g_volumetricBaseDensity <= 0.00001f ||
        !IsVolumetricShaderReady()) {
        return false;
    }
    int screenWidth = 0;
    int screenHeight = 0;
    GetDrawScreenSize(&screenWidth, &screenHeight);
    if (screenWidth <= 0 || screenHeight <= 0) {
        return false;
    }
    // 解像度倍率と段数はエディタ設定とシェーダー品質の両方で
    // 上限を付ける。積分結果は滑らかなため、落としても破綻しにくい。
    const float qualityCap = tuning.shader.quality <= 0 ? 0.35f
                             : tuning.shader.quality == 1 ? 0.65f
                                                          : 1.0f;
    const float resolutionScale =
        std::min(std::clamp(lights.volumetricResolutionScale, 0.25f,
                            1.0f),
                 qualityCap);
    const int textureWidth = std::clamp(
        static_cast<int>(screenWidth * resolutionScale), 64, 1920);
    const int textureHeight = std::clamp(
        static_cast<int>(screenHeight * resolutionScale), 64, 1080);
    if (!EnsureVolumetricTextures(textureWidth, textureHeight)) {
        return false;
    }

    VECTOR forward = VSub(cameraTarget, cameraPosition);
    const float forwardLength = VSize(forward);
    if (forwardLength <= 0.0001f ||
        !std::isfinite(fieldOfViewRadians)) {
        return false;
    }
    forward = VScale(forward, 1.0f / forwardLength);
    const VECTOR upHint = std::abs(forward.y) > 0.95f
                              ? VGet(0.0f, 0.0f, 1.0f)
                              : VGet(0.0f, 1.0f, 0.0f);
    const VECTOR right = VNorm(VCross(upHint, forward));
    const VECTOR up = VCross(forward, right);
    const float maxDistance =
        std::clamp(lights.volumetricMaxDistance, 20.0f, 250.0f);

    if (SetDrawScreen(g_volumetricDepthTextureHandle) != 0) {
        return false;
    }
    // 深度の初期値は最遠（1）。背景色は元へ戻す。
    SetBackgroundColor(255, 255, 255);
    ClearDrawScreen();
    SetBackgroundColor(0, 0, 0);
    SetCameraNearFar(0.1f, 400.0f);
    SetupCamera_Perspective(
        std::clamp(fieldOfViewRadians, 0.2f, 2.4f));
    SetCameraPositionAndTargetAndUpVec(cameraPosition, cameraTarget, up);
    // 投影倍率と中心は、本カメラで実際に投影して測る。画角が
    // 縦横どちら基準かや画面中心のずれに依存しないためである。
    const VECTOR centerPoint =
        VAdd(cameraPosition, VScale(forward, 10.0f));
    const VECTOR rightPoint =
        VAdd(centerPoint, VScale(right, 10.0f));
    const VECTOR upPoint = VAdd(centerPoint, VScale(up, 10.0f));
    const VECTOR centerScreen = ConvWorldPosToScreenPos(centerPoint);
    const VECTOR rightScreen = ConvWorldPosToScreenPos(rightPoint);
    const VECTOR upScreen = ConvWorldPosToScreenPos(upPoint);
    const float centerU =
        centerScreen.x / static_cast<float>(textureWidth);
    const float centerV =
        centerScreen.y / static_cast<float>(textureHeight);
    const float scaleX =
        2.0f * (rightScreen.x / static_cast<float>(textureWidth) -
                centerU);
    const float scaleY =
        2.0f * (centerV -
                upScreen.y / static_cast<float>(textureHeight));
    if (!std::isfinite(scaleX) || !std::isfinite(scaleY) ||
        scaleX <= 0.1f || scaleX >= 10.0f || scaleY <= 0.1f ||
        scaleY >= 10.0f) {
        // 描画先は呼び出し側が戻す約束のため、ここでは触らない。
        return false;
    }

    const int stepCap = tuning.shader.quality <= 0 ? 16
                        : tuning.shader.quality == 1 ? 32
                                                     : 64;
    g_volumetricParameters = VolumetricParameters{};
    g_volumetricParameters.cameraX = cameraPosition.x;
    g_volumetricParameters.cameraY = cameraPosition.y;
    g_volumetricParameters.cameraZ = cameraPosition.z;
    g_volumetricParameters.maxDistance = maxDistance;
    g_volumetricParameters.rightX = right.x;
    g_volumetricParameters.rightY = right.y;
    g_volumetricParameters.rightZ = right.z;
    g_volumetricParameters.projectionScaleX = scaleX;
    g_volumetricParameters.upX = up.x;
    g_volumetricParameters.upY = up.y;
    g_volumetricParameters.upZ = up.z;
    g_volumetricParameters.projectionScaleY = scaleY;
    g_volumetricParameters.forwardX = forward.x;
    g_volumetricParameters.forwardY = forward.y;
    g_volumetricParameters.forwardZ = forward.z;
    g_volumetricParameters.projectionCenterU = centerU;
    g_volumetricParameters.projectionCenterV = centerV;
    g_volumetricParameters.density = g_volumetricBaseDensity;
    g_volumetricParameters.scatteringStrength =
        std::clamp(lights.volumetricScatteringStrength, 0.0f, 2.0f);
    g_volumetricParameters.ambientStrength =
        std::clamp(lights.volumetricAmbientStrength, 0.0f, 2.0f);
    g_volumetricParameters.anisotropy =
        std::clamp(lights.volumetricAnisotropy, -0.8f, 0.8f);
    g_volumetricParameters.heightScale =
        std::clamp(lights.volumetricHeightScale, 1.0f, 40.0f);
    g_volumetricParameters.stepCount = static_cast<float>(
        std::min(std::clamp(lights.volumetricStepCount, 8, 64),
                 stepCap));
    // 方向光の遮蔽はソフトシャドウの深度で判定する。ソフト
    // シャドウが使えないフレームでは遮蔽なしの散乱になる。
    g_volumetricParameters.shadowEnabled =
        SoftShadowIsActive() ? 1.0f : 0.0f;
    g_volumetricParameters.fogRed = tuning.arena.fogColor.red / 255.0f;
    g_volumetricParameters.fogGreen =
        tuning.arena.fogColor.green / 255.0f;
    g_volumetricParameters.fogBlue = tuning.arena.fogColor.blue / 255.0f;
    g_volumetricParameters.directionToLightX =
        g_volumetricLights.directionToLight.x;
    g_volumetricParameters.directionToLightY =
        g_volumetricLights.directionToLight.y;
    g_volumetricParameters.directionToLightZ =
        g_volumetricLights.directionToLight.z;
    g_volumetricParameters.directionalIntensity =
        g_volumetricLights.directionalIntensity;
    g_volumetricParameters.directionalRed =
        g_volumetricLights.directionalRed;
    g_volumetricParameters.directionalGreen =
        g_volumetricLights.directionalGreen;
    g_volumetricParameters.directionalBlue =
        g_volumetricLights.directionalBlue;
    for (size_t i = 0; i < kPointLights.size(); ++i) {
        g_volumetricParameters.pointPosition[i * 4] =
            g_volumetricLights.pointPositions[i].x;
        g_volumetricParameters.pointPosition[i * 4 + 1] =
            g_volumetricLights.pointPositions[i].y;
        g_volumetricParameters.pointPosition[i * 4 + 2] =
            g_volumetricLights.pointPositions[i].z;
        g_volumetricParameters.pointPosition[i * 4 + 3] =
            g_volumetricLights.pointRange;
        g_volumetricParameters.pointColor[i * 4] =
            g_volumetricLights.pointRed[i];
        g_volumetricParameters.pointColor[i * 4 + 1] =
            g_volumetricLights.pointGreen[i];
        g_volumetricParameters.pointColor[i * 4 + 2] =
            g_volumetricLights.pointBlue[i];
        g_volumetricParameters.pointColor[i * 4 + 3] =
            g_volumetricLights.pointIntensity[i];
    }
    g_volumetricParameters.texelWidth =
        1.0f / static_cast<float>(textureWidth);
    g_volumetricParameters.texelHeight =
        1.0f / static_cast<float>(textureHeight);
    if (!UploadVolumetricParameters()) {
        return false;
    }

    SetFogEnable(FALSE);
    SetUseLighting(FALSE);
    SetUseShadowMap(0, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetUseBackCulling(FALSE);
    SetDrawBright(255, 255, 255);
    // モデル側は影パスと同じく本体だけを描く経路へ入れる。
    // 深度への描き分けは DrawShadowCasterModel が行う。
    g_isInShadowPass = true;
    g_inVolumetricDepthPass = true;
    return true;
}

void EndVolumetricDepthPass()
{
    MV1SetUseOrigShader(FALSE);
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
    SetUseTextureToShader(0, -1);
    SetUseTextureToShader(1, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetFogEnable(FALSE);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetUseBackCulling(TRUE);
    SetDrawBright(255, 255, 255);
    // 描画先とカメラは呼び出し側が戻す（影パスと同じ約束）。
    g_isInShadowPass = false;
    g_inVolumetricDepthPass = false;
    g_volumetricReady = g_volumetricDepthTextureHandle != -1 &&
                        g_volumetricBufferHandle != -1;
}

bool IsInVolumetricDepthPass()
{
    return g_inVolumetricDepthPass;
}

bool IsVolumetricReady()
{
    return g_volumetricReady && !g_inVolumetricDepthPass;
}

void InvalidateVolumetric()
{
    g_volumetricReady = false;
    g_volumetricComposited = false;
}

void DrawVolumetricCasterGeometry(const VERTEX3D* vertices,
                                  int triangleCount)
{
    if (!g_inVolumetricDepthPass || vertices == nullptr ||
        triangleCount <= 0) {
        return;
    }
    g_volumetricParameters.useAlphaTexture = 0.0f;
    if (!UploadVolumetricParameters()) {
        return;
    }
    SetUseTextureToShader(0, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    constexpr int kMaxTrianglesPerDraw = 4096;
    for (int offset = 0; offset < triangleCount;
         offset += kMaxTrianglesPerDraw) {
        const int chunkTriangles =
            std::min(triangleCount - offset, kMaxTrianglesPerDraw);
        const int chunkVertices = chunkTriangles * 3;
        g_volumetricConvertedVertices.resize(
            static_cast<size_t>(chunkVertices));
        for (int index = 0; index < chunkVertices; ++index) {
            const VERTEX3D& source =
                vertices[static_cast<size_t>(offset * 3 + index)];
            VERTEX3DSHADER& destination =
                g_volumetricConvertedVertices[
                    static_cast<size_t>(index)];
            destination = VERTEX3DSHADER{};
            destination.pos = source.pos;
            destination.norm = source.norm;
            destination.dif = source.dif;
            destination.spc = source.spc;
            destination.uv.x = source.u;
            destination.uv.y = source.v;
            destination.suv.x = source.su;
            destination.suv.y = source.sv;
        }
        SetUseVertexShader(g_volumetricVertexShaders[0]);
        SetUsePixelShader(g_volumetricDepthPixelShader);
        DrawPolygon3DToShader(g_volumetricConvertedVertices.data(),
                              chunkTriangles);
    }
    SetUseVertexShader(-1);
    SetUsePixelShader(-1);
}

void DrawVolumetricOverlay(const TuningValues& tuning,
                           float densityScale, bool isMonochrome)
{
    if (!IsVolumetricReady() || g_volumetricComposited) {
        return;
    }
    const int previousDrawScreen = GetDrawScreen();
    int screenWidth = 0;
    int screenHeight = 0;
    GetDrawScreenSize(&screenWidth, &screenHeight);
    if (screenWidth <= 0 || screenHeight <= 0 ||
        g_volumetricTextureWidth <= 0 ||
        g_volumetricTextureHeight <= 0) {
        return;
    }
    g_volumetricParameters.density =
        g_volumetricBaseDensity *
        std::clamp(densityScale, 0.0f, 2.0f);
    g_volumetricParameters.monochrome = isMonochrome ? 1.0f : 0.0f;
    g_volumetricParameters.combineMode = 0.0f;
    if (!UploadVolumetricParameters()) {
        return;
    }

    // 低解像度バッファへレイマーチして、散乱光と透過率を積分する。
    if (SetDrawScreen(g_volumetricBufferHandle) != 0) {
        SetDrawScreen(previousDrawScreen);
        return;
    }
    SetBackgroundColor(0, 0, 0);
    ClearDrawScreen();
    SetFogEnable(FALSE);
    SetUseLighting(FALSE);
    SetUseShadowMap(0, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetUseZBuffer3D(FALSE);
    SetWriteZBuffer3D(FALSE);
    SetDrawBright(255, 255, 255);
    if (g_volumetricParameters.shadowEnabled > 0.5f) {
        // 方向光の遮蔽判定に使うソフトシャドウ定数と深度を渡す。
        UploadSoftShadowParameters();
        SetUseTextureToShader(1, g_softDepthTextureHandle);
    } else {
        SetUseTextureToShader(1, -1);
    }
    SetUsePixelShader(g_volumetricRaymarchPixelShader);
    DrawExtendGraph(0, 0, g_volumetricTextureWidth,
                    g_volumetricTextureHeight,
                    g_volumetricDepthTextureHandle, FALSE);
    SetUsePixelShader(-1);
    SetUseTextureToShader(0, -1);
    SetUseTextureToShader(1, -1);

    // 世界像へ戻し、透過率の乗算と散乱光の加算で合成する。
    // ブルームと分割色調はこの後のポストプロセスで掛かるため、
    // 光の筋も発光として滲み、二重に霧を掛けることはない。
    SetDrawScreen(previousDrawScreen);
    SetFogEnable(FALSE);
    SetUseZBuffer3D(FALSE);
    SetWriteZBuffer3D(FALSE);
    SetDrawMode(DX_DRAWMODE_BILINEAR);
    SetUsePixelShader(g_volumetricCombinePixelShader);
    SetDrawBlendMode(DX_BLENDMODE_MUL, 255);
    DrawExtendGraph(0, 0, screenWidth, screenHeight,
                    g_volumetricBufferHandle, FALSE);
    g_volumetricParameters.combineMode = 1.0f;
    if (UploadVolumetricParameters()) {
        SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
        DrawExtendGraph(0, 0, screenWidth, screenHeight,
                        g_volumetricBufferHandle, FALSE);
    }
    SetUsePixelShader(-1);
    SetUseTextureToShader(0, -1);
    SetUseTextureToShader(1, -1);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetDrawBright(255, 255, 255);
    SetDrawMode(tuning.lights.textureFilterEnabled
                    ? DX_DRAWMODE_BILINEAR
                    : DX_DRAWMODE_NEAREST);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetUseBackCulling(TRUE);
    g_volumetricComposited = true;
}

bool IsToonShaderAvailable(int modelHandle, const TuningValues& tuning)
{
    if (!tuning.lights.toonEnabled || !tuning.lights.toonShaderEnabled ||
        tuning.lights.toonStrength <= 0.01f || modelHandle == -1 ||
        g_isInShadowPass) {
        return false;
    }
    LoadToonShaders();
    const int category = ToonVertexCategory(modelHandle);
    return category >= 0 && category <= 2 &&
           g_toonVertexShaders[category] != -1 &&
           g_toonPixelShader != -1 && g_toonConstantBuffer != -1;
}

void DrawToonModel(int modelHandle, const TuningValues& tuning,
                   float brightnessScale, int alpha)
{
    if (PrepareToonShader(modelHandle, tuning, brightnessScale, alpha,
                          false)) {
        MV1DrawModel(modelHandle);
        EndToonShader();
        return;
    }
    MV1DrawModel(modelHandle);
}

bool DrawToonOutlineModel(int modelHandle, const TuningValues& tuning,
                          int alpha)
{
    if (tuning.lights.toonOutlineWidth <= 0.01f ||
        !PrepareToonShader(modelHandle, tuning, 1.0f, alpha, true)) {
        return false;
    }
    // 深度は書かない。後から描く本体が内側を覆い、縁だけが残る。
    SetWriteZBuffer3D(FALSE);
    MV1DrawModel(modelHandle);
    SetWriteZBuffer3D(TRUE);
    EndToonShader();
    return true;
}

void SetReceiverEnabled(bool isEnabled)
{
    if (isEnabled && g_isDynamicLightingActive) {
        SetUseLighting(TRUE);
        // ソフトシャドウ時は乗算描画で影を重ねるため、
        // DxLib標準シャドウマップは使わない（二重の影を防ぐ）。
        SetUseShadowMap(0, !SoftShadowIsActive() && g_isShadowActive
                               ? g_shadowMapHandle
                               : -1);
    } else {
        SetUseShadowMap(0, -1);
        SetUseLighting(FALSE);
    }
}

bool IsDynamicLightingActive()
{
    return g_isDynamicLightingActive;
}

bool IsShadowActive()
{
    return g_isShadowActive;
}

void OnScreenModeChanged()
{
    g_isInShadowPass = false;
    g_lastApplyElapsedSeconds = -1.0f;
    if (g_shadowMapHandle != -1) {
        DeleteShadowMap(g_shadowMapHandle);
        g_shadowMapHandle = -1;
        g_shadowMapResolution = 0;
    }
    g_shadowMapFailed = false;
    ReleaseSoftShadowResources();
    ReleaseReflectionResources();
    ReleaseVolumetricResources();
    for (int& handle : g_toonVertexShaders) {
        if (handle != -1) {
            DeleteShader(handle);
            handle = -1;
        }
    }
    if (g_toonPixelShader != -1) {
        DeleteShader(g_toonPixelShader);
        g_toonPixelShader = -1;
    }
    if (g_toonConstantBuffer != -1) {
        DeleteShaderConstantBuffer(g_toonConstantBuffer);
        g_toonConstantBuffer = -1;
    }
    g_toonShaderLoadTried = false;
    g_hasLastToonParameters = false;
    for (auto& entry : MonochromeCache()) {
        if (entry.second != -1) {
            DeleteGraph(entry.second);
        }
    }
    MonochromeCache().clear();
}

} // namespace SceneLighting
