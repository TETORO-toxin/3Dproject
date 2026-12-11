/// @file ModelPreviewRenderer.cpp
/// @brief 外部エディタ用のモデルプレビュー画像生成の実装。

#include "ModelPreviewRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "DxLib.h"

namespace {

constexpr int kPreviewSize = 512;
constexpr float kPi = 3.14159265358979323846f;

/// @brief 引用符を考慮してコマンドラインを分割する。
std::vector<std::string> SplitCommandLine(const char* commandLine)
{
    std::vector<std::string> arguments;
    std::string current;
    bool isQuoted = false;
    bool hasCurrent = false;
    for (const char* p = commandLine; p != nullptr && *p != '\0'; ++p) {
        if (*p == '"') {
            isQuoted = !isQuoted;
            hasCurrent = true;
        } else if (!isQuoted && (*p == ' ' || *p == '\t')) {
            if (hasCurrent) {
                arguments.push_back(current);
                current.clear();
                hasCurrent = false;
            }
        } else {
            current += *p;
            hasCurrent = true;
        }
    }
    if (hasCurrent) {
        arguments.push_back(current);
    }
    return arguments;
}

float ToRadians(float degrees)
{
    return degrees * kPi / 180.0f;
}

} // namespace

bool ParseModelPreviewRequest(const char* commandLine,
                              ModelPreviewRequest& request)
{
    const std::vector<std::string> arguments = SplitCommandLine(commandLine);
    for (size_t i = 0; i < arguments.size(); ++i) {
        if (arguments[i] != "--render-model-preview") {
            continue;
        }
        // model output yaw pitch animation time [modelYawOffset]
        if (i + 6 >= arguments.size()) {
            return false;
        }
        request.modelPath = arguments[i + 1];
        request.outputPath = arguments[i + 2];
        request.yawDegrees = std::strtof(arguments[i + 3].c_str(), nullptr);
        request.pitchDegrees = std::strtof(arguments[i + 4].c_str(), nullptr);
        request.animationPath = arguments[i + 5];
        request.animationTimeSeconds =
            std::strtof(arguments[i + 6].c_str(), nullptr);
        if (i + 7 < arguments.size()) {
            request.modelYawOffsetDegrees =
                std::strtof(arguments[i + 7].c_str(), nullptr);
        }
        return !request.modelPath.empty() && !request.outputPath.empty();
    }
    return false;
}

int RenderModelPreview(const ModelPreviewRequest& request)
{
    const int modelHandle = MV1LoadModel(request.modelPath.c_str());
    if (modelHandle == -1) {
        return 2;
    }

    int animationModelHandle = -1;
    int attachIndex = -1;
    if (!request.animationPath.empty() && request.animationPath != "-") {
        animationModelHandle = MV1LoadModel(request.animationPath.c_str());
        if (animationModelHandle != -1) {
            attachIndex =
                MV1AttachAnim(modelHandle, 0, animationModelHandle, FALSE);
            if (attachIndex != -1) {
                const float totalTime =
                    MV1GetAttachAnimTotalTime(modelHandle, attachIndex);
                float time = request.animationTimeSeconds;
                if (totalTime > 0.0f) {
                    time = std::fmod(time, totalTime);
                    if (time < 0.0f) {
                        time += totalTime;
                    }
                }
                MV1SetAttachAnimTime(modelHandle, attachIndex, time);
            }
        }
    }

    // メッシュの範囲から、モデルが画面へ収まる倍率と中心を求める。
    VECTOR minimum = VGet(1.0e9f, 1.0e9f, 1.0e9f);
    VECTOR maximum = VGet(-1.0e9f, -1.0e9f, -1.0e9f);
    const int meshCount = MV1GetMeshNum(modelHandle);
    for (int i = 0; i < meshCount; ++i) {
        const VECTOR meshMinimum = MV1GetMeshMinPosition(modelHandle, i);
        const VECTOR meshMaximum = MV1GetMeshMaxPosition(modelHandle, i);
        minimum.x = std::min(minimum.x, meshMinimum.x);
        minimum.y = std::min(minimum.y, meshMinimum.y);
        minimum.z = std::min(minimum.z, meshMinimum.z);
        maximum.x = std::max(maximum.x, meshMaximum.x);
        maximum.y = std::max(maximum.y, meshMaximum.y);
        maximum.z = std::max(maximum.z, meshMaximum.z);
    }
    const VECTOR size = VSub(maximum, minimum);
    const float modelHeight = std::max(size.y, 0.001f);
    const float modelWidth = std::max(std::max(size.x, size.z), 0.001f);
    // 高さ1.8m相当へ正規化し、横幅が大きいモデルはさらに縮める。
    const float scale = std::min(1.8f / modelHeight, 2.4f / modelWidth);
    const VECTOR center = VScale(VAdd(minimum, maximum), 0.5f);

    const int screenHandle = MakeScreen(kPreviewSize, kPreviewSize, TRUE);
    if (screenHandle == -1) {
        MV1DeleteModel(modelHandle);
        if (animationModelHandle != -1) {
            MV1DeleteModel(animationModelHandle);
        }
        return 3;
    }

    SetDrawScreen(screenHandle);
    // エディタ側で透過させるため、単色の緑背景で描く。
    SetBackgroundColor(0, 255, 0);
    ClearDrawScreen();
    SetUseLighting(TRUE);
    SetLightDirection(VGet(-0.4f, -0.8f, 0.45f));
    SetGlobalAmbientLight(GetColorF(0.55f, 0.58f, 0.65f, 1.0f));
    SetupCamera_Perspective(ToRadians(42.0f));
    SetCameraNearFar(0.05f, 100.0f);
    const float pitch = ToRadians(
        std::clamp(request.pitchDegrees, -60.0f, 80.0f));
    const float cameraDistance = 4.4f;
    const VECTOR cameraPosition = VGet(
        0.0f, 0.95f + std::tan(pitch) * cameraDistance, -cameraDistance);
    SetCameraPositionAndTarget_UpVecY(cameraPosition, VGet(0.0f, 0.9f, 0.0f));

    MV1SetScale(modelHandle, VGet(scale, scale, scale));
    MV1SetRotationXYZ(
        modelHandle,
        VGet(0.0f,
             ToRadians(request.yawDegrees + request.modelYawOffsetDegrees),
             0.0f));
    // 中心が原点付近、足元が地面に来るよう置く。回転で中心がずれる分は
    // 画面中央付近に収まる範囲として許容する。
    MV1SetPosition(modelHandle,
                   VGet(-center.x * scale, -minimum.y * scale,
                        -center.z * scale));
    MV1DrawModel(modelHandle);

    std::error_code error;
    const std::filesystem::path outputPath(request.outputPath);
    if (outputPath.has_parent_path()) {
        std::filesystem::create_directories(outputPath.parent_path(), error);
    }
    const int saveResult = SaveDrawScreenToPNG(
        0, 0, kPreviewSize, kPreviewSize, request.outputPath.c_str());

    SetDrawScreen(DX_SCREEN_BACK);
    DeleteGraph(screenHandle);
    if (attachIndex != -1) {
        MV1DetachAnim(modelHandle, attachIndex);
    }
    MV1DeleteModel(modelHandle);
    if (animationModelHandle != -1) {
        MV1DeleteModel(animationModelHandle);
    }
    return saveResult == 0 ? 0 : 4;
}
