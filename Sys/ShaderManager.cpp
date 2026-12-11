/// @file ShaderManager.cpp
/// @brief ポストプロセス用ピクセルシェーダーの実装。
/// @details 画面を一度オフスクリーンへ描き、最後にピクセルシェーダー付きで
///          裏画面へ転送する。シェーダーが無効・未コンパイル・読み込み失敗の
///          場合は何もせず、従来描画のまま進む。

#include "ShaderManager.h"

#include <algorithm>
#include <cctype>
#include <string>

#include "DxLib.h"
#include "TuningConfig.h"

namespace {

/// @brief 定数バッファのレイアウト。shaders/postprocess.hlsl と合わせる。
struct PostProcessParameters {
    float strength;
    float threshold;
    float vignette;
    float time;
    float tintRed;
    float tintGreen;
    float tintBlue;
    float tintAlpha;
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
    isFrameStarted_ = false;
}

void ShaderManager::Initialize(const TuningConfig& tuningConfig)
{
    tuningConfig_ = &tuningConfig;
    const ShaderTuning& shader = tuningConfig.GetValues().shader;
    if (!shader.isEnabled) {
        return;
    }
    const std::string binaryPath = ResolveShaderBinaryPath(shader);
    if (binaryPath.empty()) {
        return;
    }
    pixelShaderHandle_ = LoadPixelShader(binaryPath.c_str());
    if (pixelShaderHandle_ == -1) {
        // .pso が無い・壊れている場合は従来描画へ戻す。
        OutputDebugStringA("シェーダーを読み込めなかったため通常描画で進みます。\n");
        return;
    }
    constantBufferHandle_ =
        CreateShaderConstantBuffer(sizeof(PostProcessParameters));
}

void ShaderManager::Reload(const TuningConfig& tuningConfig)
{
    ReleaseResources();
    Initialize(tuningConfig);
}

bool ShaderManager::IsActive() const
{
    return tuningConfig_ != nullptr &&
           tuningConfig_->GetValues().shader.isEnabled &&
           isPreviewOverride_ && pixelShaderHandle_ != -1;
}

bool ShaderManager::BeginFrame()
{
    isFrameStarted_ = false;
    if (!IsActive()) {
        return false;
    }
    int width = 0;
    int height = 0;
    GetDrawScreenSize(&width, &height);
    if (width <= 0 || height <= 0) {
        return false;
    }
    if (screenHandle_ == -1 || width != screenWidth_ ||
        height != screenHeight_) {
        if (screenHandle_ != -1) {
            DeleteGraph(screenHandle_);
        }
        // MakeScreenで作る画面は描画先にできるため、そのまま使う。
        screenHandle_ = MakeScreen(width, height, FALSE);
        screenWidth_ = width;
        screenHeight_ = height;
    }
    if (screenHandle_ == -1) {
        return false;
    }
    SetDrawScreen(screenHandle_);
    ClearDrawScreen();
    isFrameStarted_ = true;
    return true;
}

void ShaderManager::EndFrame(float elapsedSeconds)
{
    if (!isFrameStarted_) {
        return;
    }
    isFrameStarted_ = false;
    SetDrawScreen(DX_SCREEN_BACK);
    ClearDrawScreen();

    if (constantBufferHandle_ != -1) {
        const ShaderTuning& shader = tuningConfig_->GetValues().shader;
        auto* parameters = static_cast<PostProcessParameters*>(
            GetBufferShaderConstantBuffer(constantBufferHandle_));
        if (parameters != nullptr) {
            parameters->strength = shader.strength;
            parameters->threshold = shader.threshold;
            parameters->vignette = shader.vignette;
            parameters->time = elapsedSeconds;
            parameters->tintRed = shader.tintColor.red / 255.0f;
            parameters->tintGreen = shader.tintColor.green / 255.0f;
            parameters->tintBlue = shader.tintColor.blue / 255.0f;
            parameters->tintAlpha = 1.0f;
            UpdateShaderConstantBuffer(constantBufferHandle_);
            SetShaderConstantBuffer(constantBufferHandle_,
                                    DX_SHADERTYPE_PIXEL, 0);
        }
    }
    SetUsePixelShader(pixelShaderHandle_);
    DrawGraph(0, 0, screenHandle_, FALSE);
    SetUsePixelShader(-1);
}
