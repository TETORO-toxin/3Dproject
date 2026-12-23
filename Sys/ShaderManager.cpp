/// @file ShaderManager.cpp
/// @brief ポストプロセスの実装。
/// @details 世界をレンダーターゲットへ描き、ブルーム等を合成して裏画面へ出す。
///          ブルームは縮小バッファ＋ガウス＋加算で作るためシェーダーの
///          コンパイルが不要。色収差・色調補正・グレイン・歪みは .pso が
///          あればピクセルシェーダー、無ければ近似描画で出す。
///          どの段階で失敗しても従来描画へ戻し、ゲームを止めない。

#include "ShaderManager.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>

#include "DebugLog.h"
#include "DxLib.h"
#include "TuningConfig.h"

namespace {

/// @brief 定数バッファのレイアウト。shaders/postprocess.hlsl と合わせる。
/// @details float4単位で並べ、パッキングのずれを避ける。
struct PostProcessParameters {
    float chromaticPixels;  ///< 色収差のずれ量（ピクセル）。
    float distortion;       ///< 放射歪みの強さ。
    float vignette;         ///< ビネットの強さ。
    float grain;            ///< フィルムグレインの強さ。
    float saturation;       ///< 彩度。1で元の色。
    float contrast;         ///< コントラスト。1で元の色。
    float temperature;      ///< 色温度寄りの調整。正で暖色。
    float strength;         ///< 色調補正全体の強さ。
    float time;             ///< 経過秒。グレインの種に使う。
    float flash;            ///< 全画面フラッシュの量。
    float damage;           ///< 被弾の赤い周辺量。
    float slowMotion;       ///< スローモーションの色調変化量。
    float tintRed;
    float tintGreen;
    float tintBlue;
    float tintAlpha;
    float flashRed;
    float flashGreen;
    float flashBlue;
    float flashAlpha;
    float resolutionWidth;
    float resolutionHeight;
    float inverseWidth;
    float inverseHeight;
    float exposure;      ///< 露出。トーンマッピングに使う。
    float toneMapping;   ///< トーンマッピングの有効量。
    float depthOfField;  ///< 被写界深度の強さ。
    float motionBlur;    ///< 残像の強さ（シェーダー側は放射ブラー近似）。
    float sharpen;       ///< 輪郭の締まり（アンシャープ）。
    float splitTone;     ///< 暗部寒色・明部暖色の分割色調。
    float reserved0;
    float reserved1;
};

bool HasExtension(const std::string& path, const char* extension)
{
    const size_t extensionLength = std::string(extension).size();
    if (path.size() < extensionLength) {
        return false;
    }
    for (size_t i = 0; i < extensionLength; ++i) {
        const char left = static_cast<char>(
            std::tolower(static_cast<unsigned char>(
                path[path.size() - extensionLength + i])));
        if (left != extension[i]) {
            return false;
        }
    }
    return true;
}

/// @brief 読み込む .pso のパスを決める。.hlsl 指定時は同名の .pso を探す。
std::string ResolveShaderBinaryPath(const ShaderTuning& shader)
{
    if (HasExtension(shader.path, ".pso")) {
        return shader.path;
    }
    if (HasExtension(shader.path, ".hlsl")) {
        return shader.path.substr(0, shader.path.size() - 5) + ".pso";
    }
    if (HasExtension(shader.sourcePath, ".hlsl")) {
        return shader.sourcePath.substr(0, shader.sourcePath.size() - 5) +
               ".pso";
    }
    return shader.path;
}

float Clamp01(float value)
{
    return std::clamp(value, 0.0f, 1.0f);
}

int ToAlpha(float amount)
{
    return static_cast<int>(std::clamp(amount, 0.0f, 1.0f) * 255.0f);
}

} // namespace

ShaderManager::~ShaderManager()
{
    ReleaseResources();
}

void ShaderManager::ReleaseResources()
{
    if (screenHandle_ != -1) {
        DeleteGraph(screenHandle_);
        screenHandle_ = -1;
    }
    if (bloomHandle_ != -1) {
        DeleteGraph(bloomHandle_);
        bloomHandle_ = -1;
    }
    if (bloomSmallHandle_ != -1) {
        DeleteGraph(bloomSmallHandle_);
        bloomSmallHandle_ = -1;
    }
    if (bloomTinyHandle_ != -1) {
        DeleteGraph(bloomTinyHandle_);
        bloomTinyHandle_ = -1;
    }
    if (previousScreenHandle_ != -1) {
        DeleteGraph(previousScreenHandle_);
        previousScreenHandle_ = -1;
    }
    if (constantBufferHandle_ != -1) {
        DeleteShaderConstantBuffer(constantBufferHandle_);
        constantBufferHandle_ = -1;
    }
    if (pixelShaderHandle_ != -1) {
        DeleteShader(pixelShaderHandle_);
        pixelShaderHandle_ = -1;
    }
    screenWidth_ = 0;
    screenHeight_ = 0;
    bloomWidth_ = 0;
    bloomHeight_ = 0;
    isFrameStarted_ = false;
    isComposited_ = false;
}

void ShaderManager::Initialize(const TuningConfig& tuningConfig)
{
    tuningConfig_ = &tuningConfig;
    const ShaderTuning& shader = tuningConfig.GetValues().shader;
    if (!shader.isEnabled) {
        return;
    }
    const std::string binaryPath = ResolveShaderBinaryPath(shader);
    if (!binaryPath.empty()) {
        pixelShaderHandle_ = LoadPixelShader(binaryPath.c_str());
    }
    if (pixelShaderHandle_ == -1) {
        // .pso が無くてもブルーム等は近似描画で出す。落とさない。
        if (!hasLoggedFallback_) {
            hasLoggedFallback_ = true;
            DebugLog::Write(
                "PostProcess: シェーダーを読み込めないため近似描画で進みます"
                " path=%s\n",
                binaryPath.c_str());
        }
        return;
    }
    constantBufferHandle_ =
        CreateShaderConstantBuffer(sizeof(PostProcessParameters));
    DebugLog::Write("PostProcess: シェーダーを読み込みました path=%s\n",
                    binaryPath.c_str());
}

void ShaderManager::OnScreenModeChanged()
{
    ReleaseResources();
    hasLoggedFallback_ = false;
}

void ShaderManager::Reload(const TuningConfig& tuningConfig)
{
    ReleaseResources();
    hasLoggedFallback_ = false;
    Initialize(tuningConfig);
}

bool ShaderManager::IsActive() const
{
    return tuningConfig_ != nullptr &&
           tuningConfig_->GetValues().shader.isEnabled &&
           isPreviewOverride_;
}

void ShaderManager::UpdateEffects(float deltaTime, float slowMotionAmount,
                                  float aimAmount, float motionAmount)
{
    elapsedSeconds_ += deltaTime;
    const float decay = std::exp(-deltaTime * 6.0f);
    const float slowDecay = std::exp(-deltaTime * 3.5f);
    chromaticPulse_ *= decay;
    bloomPulse_ *= decay;
    flashAmount_ *= std::exp(-deltaTime * 9.0f);
    damageAmount_ *= slowDecay;
    distortionPulse_ *= decay;
    invertAmount_ *= std::exp(-deltaTime * 14.0f);
    // スローモーションの色調は急に切り替わらないよう追従させる。
    const float follow = 1.0f - std::exp(-deltaTime * 8.0f);
    slowMotionAmount_ +=
        (Clamp01(slowMotionAmount) - slowMotionAmount_) * follow;
    aimAmount_ += (Clamp01(aimAmount) - aimAmount_) * follow;
    motionAmount_ +=
        (Clamp01(motionAmount) - motionAmount_) *
        (1.0f - std::exp(-deltaTime * 12.0f));

    // FPSが落ちたらブルームの段数を落とし、戻ったら段階的に復帰する。
    if (deltaTime > 0.0001f) {
        const float frameRate = 1.0f / deltaTime;
        smoothedFrameRate_ = smoothedFrameRate_ <= 0.0f
                                 ? frameRate
                                 : smoothedFrameRate_ * 0.95f +
                                       frameRate * 0.05f;
        autoQualityCooldown_ =
            std::max(0.0f, autoQualityCooldown_ - deltaTime);
        if (tuningConfig_ != nullptr &&
            tuningConfig_->GetValues().shader.autoQuality) {
            // 段数を変えた直後は再判定しない。平滑FPSを書き換えて
            // すぐ戻すと、ブルームの段数が往復して明るさが点滅する。
            if (autoQualityCooldown_ <= 0.0f &&
                smoothedFrameRate_ < 45.0f && autoQualityLevel_ > 0) {
                --autoQualityLevel_;
                autoQualityCooldown_ = 2.5f;
            } else if (autoQualityCooldown_ <= 0.0f &&
                       smoothedFrameRate_ > 57.0f &&
                       autoQualityLevel_ < 2) {
                ++autoQualityLevel_;
                autoQualityCooldown_ = 2.5f;
            }
        } else {
            autoQualityLevel_ = 2;
        }
    }
}

void ShaderManager::TriggerJustEffect()
{
    if (tuningConfig_ == nullptr) {
        return;
    }
    const ShaderTuning& shader = tuningConfig_->GetValues().shader;
    const float amount = shader.eventStrength * shader.justEffectStrength;
    if (amount <= 0.0f) {
        return;
    }
    chromaticPulse_ = std::max(chromaticPulse_, amount);
    bloomPulse_ = std::max(bloomPulse_, amount);
    distortionPulse_ = std::max(distortionPulse_, amount * 0.7f);
    // 仕様のジャスト色反転。短く強く反転させてすぐ戻す。
    invertAmount_ = std::max(
        invertAmount_,
        std::clamp(amount * shader.justInvertStrength, 0.0f, 1.0f));
    flashAmount_ = std::max(flashAmount_, amount * 0.35f);
    flashRed_ = 1.0f;
    flashGreen_ = 0.95f;
    flashBlue_ = 0.78f;
}

void ShaderManager::TriggerDamageEffect(float damageRatio)
{
    if (tuningConfig_ == nullptr) {
        return;
    }
    const ShaderTuning& shader = tuningConfig_->GetValues().shader;
    const float amount = shader.eventStrength *
                         shader.damageEffectStrength *
                         std::clamp(damageRatio * 4.0f, 0.35f, 1.0f);
    if (amount <= 0.0f) {
        return;
    }
    damageAmount_ = std::max(damageAmount_, amount);
    chromaticPulse_ = std::max(chromaticPulse_, amount * 0.5f);
}

void ShaderManager::TriggerStyleRankEffect()
{
    if (tuningConfig_ == nullptr) {
        return;
    }
    const ShaderTuning& shader = tuningConfig_->GetValues().shader;
    const float amount = shader.eventStrength * shader.styleEffectStrength;
    if (amount <= 0.0f) {
        return;
    }
    bloomPulse_ = std::max(bloomPulse_, amount * 0.8f);
    flashAmount_ = std::max(flashAmount_, amount * 0.22f);
    flashRed_ = 1.0f;
    flashGreen_ = 0.85f;
    flashBlue_ = 0.45f;
}

void ShaderManager::TriggerTitleAccentEffect()
{
    if (tuningConfig_ == nullptr) {
        return;
    }
    const ShaderTuning& shader = tuningConfig_->GetValues().shader;
    const float amount = shader.eventStrength * shader.titleEffectStrength;
    if (amount <= 0.0f) {
        return;
    }
    bloomPulse_ = std::max(bloomPulse_, amount);
    distortionPulse_ = std::max(distortionPulse_, amount * 0.5f);
    flashAmount_ = std::max(flashAmount_, amount * 0.3f);
    flashRed_ = 1.0f;
    flashGreen_ = 0.82f;
    flashBlue_ = 0.4f;
}

bool ShaderManager::EnsureBuffers(int width, int height)
{
    const ShaderTuning& shader = tuningConfig_->GetValues().shader;
    const float scale = std::clamp(shader.resolutionScale, 0.125f, 1.0f);
    const int bloomWidth =
        std::max(64, static_cast<int>(width * scale));
    const int bloomHeight =
        std::max(64, static_cast<int>(height * scale));
    // 世界は描画先画像へ描くため、裏画面ではなく描画先画像側へ
    // マルチサンプルを設定する。軽量品質では切って負荷を守る。
    int antiAliasingSamples = shader.quality <= 0
                                  ? 0
                                  : std::clamp(shader.antiAliasingSamples,
                                               0, 8);
    antiAliasingSamples = antiAliasingSamples >= 8 ? 8
                          : antiAliasingSamples >= 4 ? 4
                          : antiAliasingSamples >= 2 ? 2
                                                     : 0;
    if (screenHandle_ != -1 && width == screenWidth_ &&
        height == screenHeight_ && bloomWidth == bloomWidth_ &&
        bloomHeight == bloomHeight_ &&
        antiAliasingSamples == antiAliasingSamples_) {
        return true;
    }
    ReleaseResources();
    antiAliasingSamples_ = antiAliasingSamples;
    // MakeScreenで作る画面は描画先にできるため、そのまま使う。
    SetCreateDrawValidGraphMultiSample(
        antiAliasingSamples, antiAliasingSamples >= 4 ? 2 : 0);
    screenHandle_ = MakeScreen(width, height, FALSE);
    if (screenHandle_ == -1 && antiAliasingSamples > 0) {
        // 対応していない機体では、AAなしで作り直して従来描画へ戻す。
        antiAliasingSamples_ = 0;
        SetCreateDrawValidGraphMultiSample(0, 0);
        screenHandle_ = MakeScreen(width, height, FALSE);
    }
    // ブルーム等の縮小バッファへは掛けず、負荷とぼけを増やさない。
    SetCreateDrawValidGraphMultiSample(0, 0);
    bloomHandle_ = MakeScreen(bloomWidth, bloomHeight, FALSE);
    bloomSmallHandle_ =
        MakeScreen(std::max(32, bloomWidth / 2),
                   std::max(32, bloomHeight / 2), FALSE);
    bloomTinyHandle_ =
        MakeScreen(std::max(16, bloomWidth / 4),
                   std::max(16, bloomHeight / 4), FALSE);
    previousScreenHandle_ = MakeScreen(bloomWidth, bloomHeight, FALSE);
    screenWidth_ = width;
    screenHeight_ = height;
    bloomWidth_ = bloomWidth;
    bloomHeight_ = bloomHeight;
    if (screenHandle_ == -1) {
        // レンダーターゲットを作れない場合は従来描画へ戻す。
        // 部分的に作れたバッファも残さない。
        if (!hasLoggedFallback_) {
            hasLoggedFallback_ = true;
            DebugLog::Write(
                "PostProcess: レンダーターゲット作成に失敗したため"
                "従来描画で進みます %dx%d\n",
                width, height);
        }
        ReleaseResources();
        return false;
    }
    // ブルーム用だけ失敗した場合は、合成自体は続けてブルームを省く。
    if (bloomHandle_ == -1 && bloomSmallHandle_ != -1) {
        DeleteGraph(bloomSmallHandle_);
        bloomSmallHandle_ = -1;
    }
    // バッファを作り直すとシェーダーも解放されるため読み直す。
    if (tuningConfig_ != nullptr) {
        const TuningConfig& config = *tuningConfig_;
        const std::string binaryPath =
            ResolveShaderBinaryPath(config.GetValues().shader);
        if (!binaryPath.empty()) {
            pixelShaderHandle_ = LoadPixelShader(binaryPath.c_str());
            if (pixelShaderHandle_ != -1) {
                constantBufferHandle_ = CreateShaderConstantBuffer(
                    sizeof(PostProcessParameters));
            }
        }
    }
    return true;
}

bool ShaderManager::BeginFrame()
{
    isFrameStarted_ = false;
    isComposited_ = false;
    if (!IsActive()) {
        return false;
    }
    int width = 0;
    int height = 0;
    GetDrawScreenSize(&width, &height);
    if (width <= 0 || height <= 0 || !EnsureBuffers(width, height)) {
        return false;
    }
    if (SetDrawScreen(screenHandle_) != 0) {
        SetDrawScreen(DX_SCREEN_BACK);
        if (!hasLoggedFallback_) {
            hasLoggedFallback_ = true;
            DebugLog::Write(
                "PostProcess: 描画先切替に失敗したため従来描画で進みます\n");
        }
        return false;
    }
    ClearDrawScreen();
    isFrameStarted_ = true;
    return true;
}

void ShaderManager::RestoreWorldDrawScreen()
{
    if (isFrameStarted_ && !isComposited_ && screenHandle_ != -1) {
        SetDrawScreen(screenHandle_);
    } else {
        SetDrawScreen(DX_SCREEN_BACK);
    }
}

void ShaderManager::DrawBloom(int width, int height, float strength)
{
    const ShaderTuning& shader = tuningConfig_->GetValues().shader;
    if (!shader.bloomEnabled || strength <= 0.001f ||
        bloomHandle_ == -1) {
        return;
    }
    const int quality = std::min(shader.quality, autoQualityLevel_);
    // 明るい部分だけを縮小バッファへ入れる。定数を引いてしきい値以下を消す。
    SetDrawScreen(bloomHandle_);
    ClearDrawScreen();
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    DrawExtendGraph(0, 0, bloomWidth_, bloomHeight_, screenHandle_, FALSE);
    const int thresholdAlpha =
        ToAlpha(shader.threshold * shader.threshold);
    if (thresholdAlpha > 0) {
        SetDrawBlendMode(DX_BLENDMODE_SUB, thresholdAlpha);
        DrawBox(0, 0, bloomWidth_, bloomHeight_, GetColor(255, 255, 255),
                TRUE);
    }
    // GraphFilterの対象を描画先にしていると効かないため、先に切り替える。
    SetDrawScreen(DX_SCREEN_BACK);
    GraphFilter(bloomHandle_, DX_GRAPH_FILTER_GAUSS, 8, 100);
    SetDrawBlendMode(DX_BLENDMODE_ADD, ToAlpha(strength));
    DrawExtendGraph(0, 0, width, height, bloomHandle_, FALSE);

    // 標準以上ではさらに小さい段を重ね、広い光の回り込みを作る。
    if (quality >= 1 && bloomSmallHandle_ != -1) {
        const int smallWidth = std::max(32, bloomWidth_ / 2);
        const int smallHeight = std::max(32, bloomHeight_ / 2);
        SetDrawScreen(bloomSmallHandle_);
        ClearDrawScreen();
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        DrawExtendGraph(0, 0, smallWidth, smallHeight, bloomHandle_, FALSE);
        SetDrawScreen(DX_SCREEN_BACK);
        GraphFilter(bloomSmallHandle_, DX_GRAPH_FILTER_GAUSS, 8, 100);
        SetDrawBlendMode(DX_BLENDMODE_ADD, ToAlpha(strength * 0.6f));
        DrawExtendGraph(0, 0, width, height, bloomSmallHandle_, FALSE);
    }
    // 高品質では最外段を重ね、映画的な広いハレーションにする。
    if (quality >= 2 && bloomTinyHandle_ != -1 &&
        bloomSmallHandle_ != -1) {
        const int tinyWidth = std::max(16, bloomWidth_ / 4);
        const int tinyHeight = std::max(16, bloomHeight_ / 4);
        SetDrawScreen(bloomTinyHandle_);
        ClearDrawScreen();
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        DrawExtendGraph(0, 0, tinyWidth, tinyHeight, bloomSmallHandle_,
                        FALSE);
        SetDrawScreen(DX_SCREEN_BACK);
        GraphFilter(bloomTinyHandle_, DX_GRAPH_FILTER_GAUSS, 8, 100);
        SetDrawBlendMode(DX_BLENDMODE_ADD, ToAlpha(strength * 0.35f));
        DrawExtendGraph(0, 0, width, height, bloomTinyHandle_, FALSE);
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void ShaderManager::DrawFallbackGrade(int width, int height)
{
    const ShaderTuning& shader = tuningConfig_->GetValues().shader;
    // スローモーション中は寒色へ寄せ、通常時は設定の色味を薄く重ねる。
    const float slow = slowMotionAmount_ * shader.eventStrength *
                       shader.slowMotionEffectStrength;
    if (shader.gradeEnabled) {
        const int tintAlpha = ToAlpha(0.10f * shader.strength);
        if (tintAlpha > 0) {
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, tintAlpha);
            DrawBox(0, 0, width, height,
                    GetColor(shader.tintColor.red, shader.tintColor.green,
                             shader.tintColor.blue),
                    TRUE);
        }
        const float temperature =
            shader.temperature + slow * -0.35f;
        if (std::abs(temperature) > 0.01f) {
            SetDrawBlendMode(DX_BLENDMODE_ALPHA,
                             ToAlpha(std::abs(temperature) * 0.16f));
            DrawBox(0, 0, width, height,
                    temperature > 0.0f ? GetColor(255, 170, 90)
                                       : GetColor(90, 170, 255),
                    TRUE);
        }
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void ShaderManager::DrawVignetteAndFlash(int width, int height)
{
    const ShaderTuning& shader = tuningConfig_->GetValues().shader;
    const float slow = slowMotionAmount_ * shader.eventStrength *
                       shader.slowMotionEffectStrength;
    float vignette = shader.vignetteEnabled ? shader.vignette : 0.0f;
    vignette += slow * 0.55f;
    if (vignette > 0.001f && pixelShaderHandle_ == -1) {
        // 周辺から中心へ向けて薄くなる帯を重ねる。
        constexpr int kSteps = 18;
        const int maxDepth = std::min(width, height) / 3;
        for (int step = 0; step < kSteps; ++step) {
            const float rate = static_cast<float>(step) / kSteps;
            const int inset = static_cast<int>(maxDepth * rate);
            const int alpha = ToAlpha(vignette * 0.16f *
                                      (1.0f - rate) * (1.0f - rate));
            if (alpha <= 0) {
                continue;
            }
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
            const unsigned int black = GetColor(0, 0, 0);
            DrawBox(inset, inset, width - inset, inset + maxDepth / kSteps + 1,
                    black, TRUE);
            DrawBox(inset, height - inset - maxDepth / kSteps - 1,
                    width - inset, height - inset, black, TRUE);
            DrawBox(inset, inset, inset + maxDepth / kSteps + 1,
                    height - inset, black, TRUE);
            DrawBox(width - inset - maxDepth / kSteps - 1, inset,
                    width - inset, height - inset, black, TRUE);
        }
    }
    if (damageAmount_ > 0.001f && pixelShaderHandle_ == -1) {
        constexpr int kSteps = 12;
        const int maxDepth = std::min(width, height) / 4;
        for (int step = 0; step < kSteps; ++step) {
            const float rate = static_cast<float>(step) / kSteps;
            const int inset = static_cast<int>(maxDepth * rate);
            const int alpha =
                ToAlpha(damageAmount_ * 0.35f * (1.0f - rate));
            if (alpha <= 0) {
                continue;
            }
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
            const unsigned int red = GetColor(220, 20, 30);
            DrawBox(inset, inset, width - inset, inset + maxDepth / kSteps + 1,
                    red, TRUE);
            DrawBox(inset, height - inset - maxDepth / kSteps - 1,
                    width - inset, height - inset, red, TRUE);
            DrawBox(inset, inset, inset + maxDepth / kSteps + 1,
                    height - inset, red, TRUE);
            DrawBox(width - inset - maxDepth / kSteps - 1, inset,
                    width - inset, height - inset, red, TRUE);
        }
    }
    if (invertAmount_ > 0.001f && pixelShaderHandle_ == -1) {
        // .psoが無い場合は真の反転ができないため、白い閃光で近似する。
        SetDrawBlendMode(DX_BLENDMODE_ADD, ToAlpha(invertAmount_ * 0.55f));
        DrawBox(0, 0, width, height, GetColor(255, 250, 235), TRUE);
    }
    if (flashAmount_ > 0.001f && pixelShaderHandle_ == -1) {
        SetDrawBlendMode(DX_BLENDMODE_ADD, ToAlpha(flashAmount_ * 0.5f));
        DrawBox(0, 0, width, height,
                GetColor(static_cast<int>(flashRed_ * 255.0f),
                         static_cast<int>(flashGreen_ * 255.0f),
                         static_cast<int>(flashBlue_ * 255.0f)),
                TRUE);
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void ShaderManager::DrawGrain(int width, int height, float strength)
{
    if (strength <= 0.001f || pixelShaderHandle_ != -1) {
        return;
    }
    // 固定配列の疑似乱数で点を打ち、確保も乱数初期化もしない。
    // 点を1つずつ描くため、数がそのまま描画回数になる。
    // 見た目を保てる範囲で上限を抑え、FPSを削らない。
    const int count = std::min(
        320, static_cast<int>(strength * 6400.0f));
    std::uint32_t seed =
        static_cast<std::uint32_t>(elapsedSeconds_ * 60.0f) * 2654435761u + 1u;
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, ToAlpha(strength * 2.2f));
    for (int i = 0; i < count; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const int x = static_cast<int>(seed % static_cast<std::uint32_t>(width));
        seed = seed * 1664525u + 1013904223u;
        const int y =
            static_cast<int>(seed % static_cast<std::uint32_t>(height));
        const int bright = (seed >> 24) & 0xFF;
        DrawBox(x, y, x + 2, y + 2, GetColor(bright, bright, bright), TRUE);
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void ShaderManager::CompositeWorld()
{
    if (!isFrameStarted_ || isComposited_) {
        return;
    }
    isComposited_ = true;
    isFrameStarted_ = false;
    const ShaderTuning& shader = tuningConfig_->GetValues().shader;
    const int width = screenWidth_;
    const int height = screenHeight_;

    SetDrawScreen(DX_SCREEN_BACK);
    if (screenHandle_ == -1 || width <= 0 || height <= 0) {
        // 合成元が無いのに裏画面を消すと、世界だけが消えて見える。
        return;
    }
    ClearDrawScreen();
    SetFogEnable(FALSE);
    SetUseBackCulling(TRUE);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetDrawBright(255, 255, 255);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);

    const float slow = slowMotionAmount_ * shader.eventStrength *
                       shader.slowMotionEffectStrength;
    const float chromatic = shader.chromaticEnabled
                                ? shader.chromaticStrength +
                                      chromaticPulse_ * 5.0f + slow * 1.2f
                                : 0.0f;
    const float distortion = shader.distortionEnabled
                                 ? distortionPulse_ *
                                       shader.distortionStrength
                                 : 0.0f;

    if (pixelShaderHandle_ != -1 && constantBufferHandle_ != -1) {
        auto* parameters = static_cast<PostProcessParameters*>(
            GetBufferShaderConstantBuffer(constantBufferHandle_));
        if (parameters != nullptr) {
            parameters->chromaticPixels = chromatic;
            parameters->distortion = distortion;
            parameters->vignette =
                (shader.vignetteEnabled ? shader.vignette : 0.0f) +
                slow * 0.55f;
            parameters->grain =
                shader.grainEnabled ? shader.grainStrength : 0.0f;
            parameters->saturation =
                shader.gradeEnabled
                    ? shader.saturation * (1.0f - slow * 0.45f)
                    : 1.0f;
            parameters->contrast =
                shader.gradeEnabled ? shader.contrast : 1.0f;
            parameters->temperature =
                shader.gradeEnabled ? shader.temperature - slow * 0.35f
                                    : 0.0f;
            parameters->strength = shader.strength;
            parameters->time = elapsedSeconds_;
            parameters->flash = flashAmount_;
            parameters->damage = damageAmount_;
            parameters->slowMotion = slow;
            parameters->tintRed = shader.tintColor.red / 255.0f;
            parameters->tintGreen = shader.tintColor.green / 255.0f;
            parameters->tintBlue = shader.tintColor.blue / 255.0f;
            parameters->tintAlpha = 1.0f;
            parameters->flashRed = flashRed_;
            parameters->flashGreen = flashGreen_;
            parameters->flashBlue = flashBlue_;
            // flashAlpha枠は色反転量として使う（hlsl側と合わせる）。
            parameters->flashAlpha = invertAmount_;
            parameters->resolutionWidth = static_cast<float>(width);
            parameters->resolutionHeight = static_cast<float>(height);
            parameters->inverseWidth = 1.0f / static_cast<float>(width);
            parameters->inverseHeight = 1.0f / static_cast<float>(height);
            parameters->exposure = shader.exposure;
            parameters->toneMapping = shader.toneMappingEnabled ? 1.0f : 0.0f;
            parameters->depthOfField =
                shader.depthOfFieldEnabled
                    ? aimAmount_ * shader.depthOfFieldStrength
                    : 0.0f;
            // 品質0（軽量）ではモーションブラーを切る。
            parameters->motionBlur =
                shader.motionBlurEnabled &&
                        std::min(shader.quality, autoQualityLevel_) >= 1
                    ? motionAmount_ * shader.motionBlurStrength
                    : 0.0f;
            parameters->sharpen =
                std::min(shader.quality, autoQualityLevel_) >= 1
                    ? shader.sharpenStrength * shader.strength
                    : 0.0f;
            parameters->splitTone =
                shader.gradeEnabled
                    ? shader.splitToneStrength * shader.strength
                    : 0.0f;
            parameters->reserved0 = 0.0f;
            parameters->reserved1 = 0.0f;
            UpdateShaderConstantBuffer(constantBufferHandle_);
            SetShaderConstantBuffer(constantBufferHandle_,
                                    DX_SHADERTYPE_PIXEL, 0);
        }
        SetUsePixelShader(pixelShaderHandle_);
        DrawGraph(0, 0, screenHandle_, FALSE);
        SetUsePixelShader(-1);
    } else if (chromatic > 0.05f) {
        // 色収差の近似。RGBを分けてずらし、加算で戻す。
        const int offset = std::max(1, static_cast<int>(chromatic));
        SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
        SetDrawBright(255, 0, 0);
        DrawGraph(offset, 0, screenHandle_, FALSE);
        SetDrawBright(0, 255, 0);
        DrawGraph(0, 0, screenHandle_, FALSE);
        SetDrawBright(0, 0, 255);
        DrawGraph(-offset, 0, screenHandle_, FALSE);
        SetDrawBright(255, 255, 255);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    } else {
        DrawGraph(0, 0, screenHandle_, FALSE);
    }

    // 放射ブラー寄りの近似。中心から少し拡大した像を薄く重ねる。
    if (distortion > 0.001f && pixelShaderHandle_ == -1) {
        const int expand =
            static_cast<int>(distortion * width * 0.012f) + 1;
        SetDrawBlendMode(DX_BLENDMODE_ADD, ToAlpha(distortion * 0.35f));
        DrawExtendGraph(-expand, -expand, width + expand, height + expand,
                        screenHandle_, FALSE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    // 輪郭の締まりはシェーダーが無いときも近似で出す。
    // 被写界深度でぼかす前に効かせ、ぼけを輪郭として拾わない。
    if (pixelShaderHandle_ == -1 &&
        std::min(shader.quality, autoQualityLevel_) >= 1) {
        DrawSharpenFallback(width, height,
                            shader.sharpenStrength * shader.strength);
    }
    // 被写界深度の近似描画はシェーダーが無いときだけ出す。
    // シェーダー側でもぼかすため、両方重ねると二重に効いてしまう。
    if (shader.depthOfFieldEnabled && pixelShaderHandle_ == -1) {
        DrawDepthOfField(width, height,
                         aimAmount_ * shader.depthOfFieldStrength);
    }
    if (shader.motionBlurEnabled &&
        std::min(shader.quality, autoQualityLevel_) >= 1) {
        // シェーダー側の放射ブラーと残像を重ねると二重にぼける。
        // .pso がある間は残像の描画だけ止め、前フレーム像の
        // 保存は続けて、切り替わった瞬間に古い像が出ないようにする。
        DrawMotionAfterimage(
            width, height,
            pixelShaderHandle_ == -1
                ? motionAmount_ * shader.motionBlurStrength
                : 0.0f);
    }
    if (pixelShaderHandle_ == -1 && shader.toneMappingEnabled &&
        std::abs(shader.exposure - 1.0f) > 0.01f) {
        // 露出の近似。明るくする場合は加算、暗くする場合は黒を重ねる。
        const float amount = std::clamp(
            std::abs(shader.exposure - 1.0f) * 0.35f, 0.0f, 0.5f);
        SetDrawBlendMode(shader.exposure > 1.0f ? DX_BLENDMODE_ADD
                                                : DX_BLENDMODE_ALPHA,
                         ToAlpha(amount));
        DrawBox(0, 0, width, height,
                shader.exposure > 1.0f ? GetColor(255, 248, 235)
                                       : GetColor(0, 0, 0),
                TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    const float bloomStrength =
        shader.bloomStrength * shader.strength *
        (1.0f + bloomPulse_ * 1.6f);
    DrawBloom(width, height, bloomStrength);
    if (pixelShaderHandle_ == -1) {
        DrawFallbackGrade(width, height);
    }
    DrawVignetteAndFlash(width, height);
    DrawGrain(width, height,
              shader.grainEnabled ? shader.grainStrength : 0.0f);
    SetDrawBright(255, 255, 255);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetFogEnable(FALSE);
    SetUseBackCulling(TRUE);
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
}

void ShaderManager::DrawSharpenFallback(int width, int height,
                                        float strength)
{
    // アンシャープの近似。縮小してぼかした像を引いてから元の像を
    // 足し直し、輪郭の差だけを強める。縮小バッファは残像用を
    // 借りる（この直後に残像側が現在の像で上書きする）。
    if (strength <= 0.01f || previousScreenHandle_ == -1 ||
        bloomWidth_ <= 0 || bloomHeight_ <= 0) {
        return;
    }
    const float amount = std::clamp(strength, 0.0f, 1.0f) * 0.22f;
    SetDrawScreen(previousScreenHandle_);
    ClearDrawScreen();
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    DrawExtendGraph(0, 0, bloomWidth_, bloomHeight_, screenHandle_, FALSE);
    SetDrawScreen(DX_SCREEN_BACK);
    GraphFilter(previousScreenHandle_, DX_GRAPH_FILTER_GAUSS, 8, 100);
    SetDrawBlendMode(DX_BLENDMODE_SUB, ToAlpha(amount));
    DrawExtendGraph(0, 0, width, height, previousScreenHandle_, FALSE);
    SetDrawBlendMode(DX_BLENDMODE_ADD, ToAlpha(amount));
    DrawGraph(0, 0, screenHandle_, FALSE);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void ShaderManager::DrawDepthOfField(int width, int height, float strength)
{
    // 深度バッファを使わない近似。縮小＋ガウスでぼかした像を、
    // 画面周辺ほど濃く重ね、中央（照準とプレイヤー付近）は鮮明に残す。
    // 帯ごとに、描画先と対応する範囲だけを切り取って重ねる。
    // 画面全体を帯へ押し込むと横縞・縦縞の壊れた映像になる。
    if (strength <= 0.01f || bloomHandle_ == -1 || bloomWidth_ <= 0 ||
        bloomHeight_ <= 0) {
        return;
    }
    SetDrawScreen(bloomHandle_);
    ClearDrawScreen();
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    DrawExtendGraph(0, 0, bloomWidth_, bloomHeight_, screenHandle_, FALSE);
    SetDrawScreen(DX_SCREEN_BACK);
    GraphFilter(bloomHandle_, DX_GRAPH_FILTER_GAUSS, 16, 200);
    const float amount = std::clamp(strength, 0.0f, 1.0f);
    // 周辺から内側へ、細い帯を滑らかな濃さの変化で重ねる。
    // 内側の限界より中央側には描かず、照準付近を鮮明に残す。
    constexpr int kSteps = 48;
    const int maxInset = std::min(width, height) * 11 / 40;
    const float scaleX =
        static_cast<float>(bloomWidth_) / static_cast<float>(width);
    const float scaleY =
        static_cast<float>(bloomHeight_) / static_cast<float>(height);
    const auto drawBand = [&](int x1, int y1, int x2, int y2) {
        if (x2 <= x1 || y2 <= y1) {
            return;
        }
        const int srcX = static_cast<int>(x1 * scaleX);
        const int srcY = static_cast<int>(y1 * scaleY);
        const int srcWidth =
            std::max(1, static_cast<int>((x2 - x1) * scaleX + 0.5f));
        const int srcHeight =
            std::max(1, static_cast<int>((y2 - y1) * scaleY + 0.5f));
        DrawRectExtendGraph(x1, y1, x2, y2, srcX, srcY, srcWidth, srcHeight,
                            bloomHandle_, FALSE);
    };
    for (int step = 0; step < kSteps; ++step) {
        const float rate = static_cast<float>(step) / kSteps;
        const int inset = static_cast<int>(maxInset * rate);
        const int nextInset =
            static_cast<int>(maxInset * (step + 1) / kSteps) + 1;
        // 端で最も濃く、内側へ向けて二乗で薄くなる。
        const float falloff = (1.0f - rate) * (1.0f - rate);
        const int alpha = ToAlpha(amount * 0.75f * falloff);
        if (alpha <= 0) {
            continue;
        }
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
        drawBand(0, inset, width, nextInset);
        drawBand(0, height - nextInset, width, height - inset);
        drawBand(inset, nextInset, nextInset, height - nextInset);
        drawBand(width - nextInset, nextInset, width - inset,
                 height - nextInset);
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void ShaderManager::DrawMotionAfterimage(int width, int height,
                                         float strength)
{
    // 前フレームの縮小像を薄く重ねる残像。回避や高速移動の間だけ効く。
    if (previousScreenHandle_ == -1) {
        return;
    }
    if (strength > 0.01f) {
        const float amount = std::clamp(strength, 0.0f, 1.0f);
        // 前フレーム像を中心から少し拡大して重ね、放射方向へ流れる
        // 速度感にする。カメラ回転・ダッシュ・カット切り替えで効く。
        const int expandX =
            static_cast<int>(amount * static_cast<float>(width) * 0.012f);
        const int expandY =
            static_cast<int>(amount * static_cast<float>(height) * 0.012f);
        SetDrawBlendMode(DX_BLENDMODE_ADD, ToAlpha(amount * 0.35f));
        DrawExtendGraph(-expandX, -expandY, width + expandX,
                        height + expandY, previousScreenHandle_, FALSE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
    // 次フレーム用に現在の世界像を保存する。
    SetDrawScreen(previousScreenHandle_);
    ClearDrawScreen();
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    DrawExtendGraph(0, 0, bloomWidth_, bloomHeight_, screenHandle_, FALSE);
    SetDrawScreen(DX_SCREEN_BACK);
}

void ShaderManager::EndFrame(float elapsedSeconds)
{
    (void)elapsedSeconds;
    CompositeWorld();
}
