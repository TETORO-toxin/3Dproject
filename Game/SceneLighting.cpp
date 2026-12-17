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
std::array<int, kPointLightCount> g_pointLightHandles{{-1, -1}};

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
    return 2048;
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

void Apply(const TuningValues& tuning, const VECTOR& focusPosition,
           float elapsedSeconds)
{
    const LightsTuning& lights = tuning.lights;
    g_isDynamicLightingActive = lights.dynamicLightingEnabled;
    // テクスチャ補間。異方性フィルタの公開APIが無いため、
    // バイリニア補間で斜め面のちらつきを抑える。
    SetDrawMode(lights.textureFilterEnabled ? DX_DRAWMODE_BILINEAR
                                            : DX_DRAWMODE_NEAREST);
    if (!g_isDynamicLightingActive) {
        SetUseLighting(FALSE);
        SetLightEnable(FALSE);
        DisablePointLights();
        g_isShadowActive = false;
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
    SetLightAmbColor(ScaledColor(lights.ambientColor,
                                 0.45f * lights.ambientIntensity *
                                     brightness));
    // PBR寄りの鏡面反射。粗さが低いほど強く鋭いハイライトにし、
    // 金属面の光の回り込みを近似する（法線マップは生成テクスチャ側）。
    const float roughness = std::clamp(lights.materialRoughness, 0.0f, 1.0f);
    const float specularScale = std::clamp(lights.materialSpecularStrength,
                                           0.0f, 2.0f) *
                                (1.15f - roughness) * brightness;
    SetLightSpcColor(ScaledColor(lights.directionalColor,
                                 0.55f * specularScale));
    // 影の濃さで環境光を下げすぎると、影の中が真っ黒になって
    // テクスチャを塗りつぶしてしまう。shadowFloor を下限にして、
    // 影の中でも環境光が必ず残るようにする。
    const float shadowFloor = std::clamp(lights.shadowFloor, 0.0f, 1.0f);
    const float globalAmbientScale = std::clamp(
        std::max((1.15f - 0.65f * shadowStrength) *
                     lights.ambientIntensity * brightness,
                 shadowFloor * brightness),
        0.0f, 1.2f);
    SetGlobalAmbientLight(
        ScaledColor(lights.ambientColor, globalAmbientScale));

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
    for (int slot = 0; slot < kPointLightCount; ++slot) {
        const PointLightCandidate& candidate =
            kPointLights[static_cast<size_t>(order[static_cast<size_t>(slot)])];
        const int handle = g_pointLightHandles[static_cast<size_t>(slot)];
        const float intensity = lights.pointLightIntensity * brightness *
                                (candidate.isPulsing ? pulse : 1.0f);
        SetLightPositionHandle(handle, candidate.position);
        SetLightRangeAttenHandle(handle, lights.pointLightRange, 1.25f,
                                 0.06f, 0.008f);
        SetLightDifColorHandle(
            handle, GetColorF(std::clamp(candidate.red * intensity, 0.0f, 1.0f),
                              std::clamp(candidate.green * intensity, 0.0f, 1.0f),
                              std::clamp(candidate.blue * intensity, 0.0f, 1.0f),
                              1.0f));
        SetLightSpcColorHandle(
            handle,
            GetColorF(std::clamp(candidate.red * intensity * 0.4f *
                                     specularScale, 0.0f, 1.0f),
                      std::clamp(candidate.green * intensity * 0.4f *
                                     specularScale, 0.0f, 1.0f),
                      std::clamp(candidate.blue * intensity * 0.4f *
                                     specularScale, 0.0f, 1.0f),
                      1.0f));
        SetLightAmbColorHandle(
            handle,
            GetColorF(std::clamp(candidate.red * intensity * 0.18f, 0.0f, 1.0f),
                      std::clamp(candidate.green * intensity * 0.18f, 0.0f, 1.0f),
                      std::clamp(candidate.blue * intensity * 0.18f, 0.0f, 1.0f),
                      1.0f));
        SetLightEnableHandle(handle, TRUE);
    }
}

bool BeginShadowPass(const TuningValues& tuning,
                     const VECTOR& focusPosition)
{
    const LightsTuning& lights = tuning.lights;
    g_isShadowActive = false;
    if (!lights.dynamicLightingEnabled || !lights.shadowEnabled) {
        return false;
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
    const VECTOR center = VGet(std::clamp(focusPosition.x, -34.0f, 34.0f), 0.0f,
                               std::clamp(focusPosition.z, -34.0f, 34.0f));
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
    return true;
}

void EndShadowPass()
{
    if (g_isShadowActive) {
        ShadowMap_DrawEnd();
    }
}

void ApplyModelShadowFloor(int modelHandle, const TuningValues& tuning,
                           float brightnessScale)
{
    if (modelHandle == -1) {
        return;
    }
    const float floorValue =
        std::clamp(tuning.lights.shadowFloor, 0.0f, 1.0f);
    const float brightness = std::clamp(brightnessScale, 0.05f, 2.0f);
    const auto scaled = [brightness](const COLOR_F& color) {
        return GetColorF(std::clamp(color.r * brightness, 0.0f, 1.0f),
                         std::clamp(color.g * brightness, 0.0f, 1.0f),
                         std::clamp(color.b * brightness, 0.0f, 1.0f),
                         color.a);
    };
    const int materialCount = MV1GetMaterialNum(modelHandle);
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
        // 元の色味は残しつつ明るさ倍率を掛け、環境光には影の中の
        // 下限（倍率ぶん暗くした値）を付ける。自己発光の強い素材でも
        // 倍率で落とせるため、モデルだけ浮いて明るくならない。
        MV1SetMaterialDifColor(modelHandle, index, scaled(original.diffuse));
        const float ambientFloor = floorValue * brightness;
        MV1SetMaterialAmbColor(
            modelHandle, index,
            GetColorF(std::max(original.ambient.r * brightness,
                               ambientFloor),
                      std::max(original.ambient.g * brightness,
                               ambientFloor),
                      std::max(original.ambient.b * brightness,
                               ambientFloor),
                      original.ambient.a));
        MV1SetMaterialSpcColor(modelHandle, index,
                               scaled(original.specular));
        MV1SetMaterialEmiColor(modelHandle, index,
                               scaled(original.emissive));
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
int GetMonochromeTexture(int originalGraphHandle, const char* textureName)
{
    static std::unordered_map<std::string, int> monochromeCache;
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

void SetReceiverEnabled(bool isEnabled)
{
    if (isEnabled && g_isDynamicLightingActive) {
        SetUseLighting(TRUE);
        SetUseShadowMap(0, g_isShadowActive ? g_shadowMapHandle : -1);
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

} // namespace SceneLighting
