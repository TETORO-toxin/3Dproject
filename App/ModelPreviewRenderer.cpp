/// @file ModelPreviewRenderer.cpp
/// @brief 外部エディタ用のモデルプレビュー画像生成の実装。

#include "ModelPreviewRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <string>
#include <unordered_map>
#include <vector>

#include "../Game/AnimationAttach.h"
#include "../Game/ModelBounds.h"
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

/// @brief 結果を書いて終了コードを返す。
int FinishGeneration(const std::string& outputPath, int resultCode,
                     const std::string& detail)
{
    WriteGenerationLog(outputPath, resultCode, detail);
    return resultCode;
}

} // namespace

void WriteGenerationLog(const std::string& outputPath, int resultCode,
                        const std::string& detail)
{
    if (outputPath.empty()) {
        return;
    }
    std::error_code error;
    const std::filesystem::path logPath(outputPath + ".log");
    if (logPath.has_parent_path()) {
        std::filesystem::create_directories(logPath.parent_path(), error);
    }
    std::ofstream output(logPath, std::ios::binary | std::ios::trunc);
    if (output) {
        output << "result=" << resultCode << " " << detail << "\n";
    }
}

bool ParseModelPreviewRequest(const char* commandLine,
                              ModelPreviewRequest& request)
{
    const std::vector<std::string> arguments = SplitCommandLine(commandLine);
    for (size_t i = 0; i < arguments.size(); ++i) {
        if (arguments[i] != "--render-model-preview") {
            continue;
        }
        // model output yaw pitch animation time
        // [modelYawOffset] [modelPitchOffset] [modelRollOffset]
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
        if (i + 8 < arguments.size()) {
            request.modelPitchOffsetDegrees =
                std::strtof(arguments[i + 8].c_str(), nullptr);
        }
        if (i + 9 < arguments.size()) {
            request.modelRollOffsetDegrees =
                std::strtof(arguments[i + 9].c_str(), nullptr);
        }
        return !request.modelPath.empty() && !request.outputPath.empty();
    }
    return false;
}

int RenderModelPreview(const ModelPreviewRequest& request)
{
    if (!std::filesystem::exists(request.modelPath)) {
        return FinishGeneration(request.outputPath, 8,
                                "model file not found: " +
                                    request.modelPath);
    }
    const int modelHandle = MV1LoadModel(request.modelPath.c_str());
    if (modelHandle == -1) {
        return FinishGeneration(request.outputPath, 2,
                                "model load failed: " + request.modelPath);
    }

    int animationModelHandle = -1;
    int attachIndex = -1;
    // アニメーションの単位違いでプレビューだけ巨大化しないよう、
    // ゲーム描画と同じ補正を収まり倍率へ掛ける。
    float animationScaleCorrection = 1.0f;
    if (!request.animationPath.empty() && request.animationPath != "-") {
        animationModelHandle = MV1LoadModel(request.animationPath.c_str());
        if (animationModelHandle == -1) {
            MV1DeleteModel(modelHandle);
            return FinishGeneration(
                request.outputPath, 9,
                "animation load failed: " + request.animationPath);
        }
        if (animationModelHandle != -1) {
            AnimationBoneMatch boneMatch = EvaluateAnimationBoneMatch(
                modelHandle, animationModelHandle);
            // 装着でモデルが飛ぶクリップは付けず、静止ポーズで描く。
            // ゲーム側と同じ判定で、プレビューだけ像が消えないようにする。
            // 補正は検証で実測に合わせて決まる（装着しても拡大しない
            // クリップでは補正なしになる）ため、検証後に読み直す。
            if (!ValidateAnimationPose(modelHandle, animationModelHandle,
                                       false, boneMatch)) {
                animationScaleCorrection = 1.0f;
            } else {
                animationScaleCorrection =
                    boneMatch.animationScaleCorrection;
                attachIndex = MV1AttachAnim(modelHandle, 0,
                                            animationModelHandle, FALSE);
            }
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
    // 横倒し補正を掛けた後の範囲で収まりと中心を決める。補正前の
    // 高さで測ると、起こしたモデルが画面からはみ出したり浮いたりする。
    const float modelPitch = ToRadians(request.modelPitchOffsetDegrees);
    const float modelYaw =
        ToRadians(request.yawDegrees + request.modelYawOffsetDegrees);
    const float modelRoll = ToRadians(request.modelRollOffsetDegrees);
    VECTOR rotatedMinimum = VGet(1.0e9f, 1.0e9f, 1.0e9f);
    VECTOR rotatedMaximum = VGet(-1.0e9f, -1.0e9f, -1.0e9f);
    for (int corner = 0; corner < 8; ++corner) {
        const VECTOR point = VGet(
            (corner & 1) != 0 ? maximum.x : minimum.x,
            (corner & 2) != 0 ? maximum.y : minimum.y,
            (corner & 4) != 0 ? maximum.z : minimum.z);
        const VECTOR rotated = ModelBounds::RotateModelPoint(
            point, modelPitch, modelYaw, modelRoll);
        rotatedMinimum.x = std::min(rotatedMinimum.x, rotated.x);
        rotatedMinimum.y = std::min(rotatedMinimum.y, rotated.y);
        rotatedMinimum.z = std::min(rotatedMinimum.z, rotated.z);
        rotatedMaximum.x = std::max(rotatedMaximum.x, rotated.x);
        rotatedMaximum.y = std::max(rotatedMaximum.y, rotated.y);
        rotatedMaximum.z = std::max(rotatedMaximum.z, rotated.z);
    }
    VECTOR size = VSub(rotatedMaximum, rotatedMinimum);
    // メッシュ範囲が測れない／異常な場合は、原点中心・身長1.8相当の
    // 仮範囲で描く。範囲の取り違いで倍率が極端になっても、下の
    // 撮り直しで像が出る倍率まで寄せる。
    const bool isBoundsValid =
        meshCount > 0 && std::isfinite(size.x) && std::isfinite(size.y) &&
        std::isfinite(size.z) && size.x > 0.0f && size.y > 0.0f &&
        size.z > 0.0f;
    if (!isBoundsValid) {
        rotatedMinimum = VGet(-0.5f, 0.0f, -0.5f);
        rotatedMaximum = VGet(0.5f, 1.8f, 0.5f);
        size = VSub(rotatedMaximum, rotatedMinimum);
    }
    const float modelHeight = std::max(size.y, 0.001f);
    const float modelWidth = std::max(std::max(size.x, size.z), 0.001f);
    // 高さ1.8m相当へ正規化し、横幅が大きいモデルはさらに縮める。
    const float scale = std::min(1.8f / modelHeight, 2.4f / modelWidth) *
                        animationScaleCorrection;
    const VECTOR center =
        VScale(VAdd(rotatedMinimum, rotatedMaximum), 0.5f);

    const int screenHandle = MakeScreen(kPreviewSize, kPreviewSize, TRUE);
    if (screenHandle == -1) {
        MV1DeleteModel(modelHandle);
        if (animationModelHandle != -1) {
            MV1DeleteModel(animationModelHandle);
        }
        return FinishGeneration(request.outputPath, 3,
                                "preview screen creation failed");
    }

    SetDrawScreen(screenHandle);
    // エディタ側で透過させるため、単色の緑背景で描く。
    SetBackgroundColor(0, 255, 0);
    SetUseLighting(TRUE);
    SetLightDirection(VGet(-0.4f, -0.8f, 0.45f));
    SetGlobalAmbientLight(GetColorF(0.55f, 0.58f, 0.65f, 1.0f));
    SetupCamera_Perspective(ToRadians(42.0f));
    SetCameraNearFar(0.01f, 1000.0f);
    const float pitch = ToRadians(
        std::clamp(request.pitchDegrees, -60.0f, 80.0f));
    const float cameraDistance = 4.4f;
    const VECTOR cameraPosition = VGet(
        0.0f, 0.95f + std::tan(pitch) * cameraDistance, -cameraDistance);
    SetCameraPositionAndTarget_UpVecY(cameraPosition, VGet(0.0f, 0.9f, 0.0f));

    // メッシュ範囲とフレーム階層の単位が食い違うモデルでは、正規化
    // 倍率が桁違いになって像が点になる／画面を覆うことがある。
    // 描いて背景以外の画素割合を測り、像が出る倍率と中心まで
    // 撮り直す。初期表示で必ず像が出ることを優先する。
    const auto drawWithScale = [&](float drawScale, bool useBoundsCenter) {
        ClearDrawScreen();
        const VECTOR position =
            useBoundsCenter
                ? VGet(-center.x * drawScale,
                       -rotatedMinimum.y * drawScale,
                       -center.z * drawScale)
                : VGet(0.0f, 0.0f, 0.0f);
        // 中心が原点付近、足元が地面に来るよう置く。倒れ補正は
        // ゲーム描画と同じ順序（ピッチ→ロール→ヨー）で掛ける。
        MV1SetMatrix(modelHandle,
                     ModelBounds::ComposeModelMatrix(
                         position, drawScale, modelPitch, modelYaw,
                         modelRoll));
        // 薄い板ポリゴンの両面表示のため裏面カリングを切る。
        SetUseBackCulling(FALSE);
        MV1DrawModel(modelHandle);
        SetUseBackCulling(TRUE);
    };
    const auto measureCoverage = []() {
        const int background = GetColor(0, 255, 0);
        int covered = 0;
        int sampled = 0;
        for (int y = 4; y < kPreviewSize; y += 8) {
            for (int x = 4; x < kPreviewSize; x += 8) {
                ++sampled;
                if (GetPixel(x, y) != background) {
                    ++covered;
                }
            }
        }
        return sampled > 0
                   ? static_cast<float>(covered) /
                         static_cast<float>(sampled)
                   : 0.0f;
    };
    constexpr float kScaleFactors[] = {1.0f,   10.0f,  100.0f, 1000.0f,
                                       0.1f,   0.01f,  0.001f};
    float bestScale = scale;
    bool bestUseBoundsCenter = true;
    float bestCoverage = -1.0f;
    float bestScore = 1.0e9f;
    for (const bool useBoundsCenter : {true, false}) {
        for (const float factor : kScaleFactors) {
            const float candidateScale = scale * factor;
            if (!std::isfinite(candidateScale) || candidateScale <= 0.0f) {
                continue;
            }
            drawWithScale(candidateScale, useBoundsCenter);
            const float coverage = measureCoverage();
            // 画面の1/4程度を占める像を最も良いものとする。
            const float score = std::abs(coverage - 0.25f);
            if (score < bestScore) {
                bestScore = score;
                bestScale = candidateScale;
                bestUseBoundsCenter = useBoundsCenter;
                bestCoverage = coverage;
            }
            if (coverage >= 0.02f && coverage <= 0.9f &&
                useBoundsCenter && factor == 1.0f) {
                break;
            }
        }
        if (bestCoverage >= 0.02f && bestCoverage <= 0.9f &&
            bestUseBoundsCenter) {
            break;
        }
    }
    drawWithScale(bestScale, bestUseBoundsCenter);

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
    if (saveResult != 0) {
        return FinishGeneration(request.outputPath, 4,
                                "preview image save failed: " +
                                    request.outputPath);
    }
    return FinishGeneration(request.outputPath, 0, "preview image saved");
}

bool ParseModelMeshExportRequest(const char* commandLine,
                                 ModelMeshExportRequest& request)
{
    const std::vector<std::string> arguments = SplitCommandLine(commandLine);
    for (size_t i = 0; i < arguments.size(); ++i) {
        if (arguments[i] != "--export-model-mesh") {
            continue;
        }
        // model output [animation] [time]
        if (i + 2 >= arguments.size()) {
            return false;
        }
        request.modelPath = arguments[i + 1];
        request.outputPath = arguments[i + 2];
        if (i + 3 < arguments.size()) {
            request.animationPath = arguments[i + 3];
        }
        if (i + 4 < arguments.size()) {
            request.animationTimeSeconds =
                std::strtof(arguments[i + 4].c_str(), nullptr);
        }
        return !request.modelPath.empty() && !request.outputPath.empty();
    }
    return false;
}

int ExportModelMesh(const ModelMeshExportRequest& request)
{
    if (!std::filesystem::exists(request.modelPath)) {
        return FinishGeneration(request.outputPath, 8,
                                "model file not found: " +
                                    request.modelPath);
    }
    const int modelHandle = MV1LoadModel(request.modelPath.c_str());
    if (modelHandle == -1) {
        return FinishGeneration(request.outputPath, 2,
                                "model load failed: " + request.modelPath);
    }

    int animationModelHandle = -1;
    int attachIndex = -1;
    if (!request.animationPath.empty() && request.animationPath != "-") {
        animationModelHandle = MV1LoadModel(request.animationPath.c_str());
        if (animationModelHandle == -1) {
            MV1DeleteModel(modelHandle);
            return FinishGeneration(
                request.outputPath, 9,
                "animation load failed: " + request.animationPath);
        }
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

    const auto cleanup = [&]() {
        MV1TerminateReferenceMesh(modelHandle, -1, TRUE);
        if (attachIndex != -1) {
            MV1DetachAnim(modelHandle, attachIndex);
        }
        MV1DeleteModel(modelHandle);
        if (animationModelHandle != -1) {
            MV1DeleteModel(animationModelHandle);
        }
    };

    // IsTransform=TRUE の参照用メッシュは、アニメーションのポーズが
    // 反映された頂点位置・法線を返す。
    if (MV1SetupReferenceMesh(modelHandle, -1, TRUE) == -1) {
        cleanup();
        return FinishGeneration(request.outputPath, 3,
                                "reference mesh setup failed");
    }
    MV1RefreshReferenceMesh(modelHandle, -1, TRUE);
    const MV1_REF_POLYGONLIST referenceMesh =
        MV1GetReferenceMesh(modelHandle, -1, TRUE);
    if (referenceMesh.PolygonNum <= 0 || referenceMesh.VertexNum <= 0 ||
        referenceMesh.Polygons == nullptr ||
        referenceMesh.Vertexs == nullptr) {
        cleanup();
        return FinishGeneration(request.outputPath, 4,
                                "reference mesh is empty");
    }

    // エディタ側の描画負荷を抑えるため、三角形数を上限へ間引く。
    constexpr int kMaxTriangles = 6000;
    const int stride = std::max(
        1, (referenceMesh.PolygonNum + kMaxTriangles - 1) / kMaxTriangles);

    struct ExportTriangle {
        int indices[3];
        int red;
        int green;
        int blue;
    };
    std::vector<VECTOR> vertices;
    std::vector<ExportTriangle> triangles;
    std::unordered_map<int, int> remappedIndex;
    vertices.reserve(static_cast<size_t>(referenceMesh.PolygonNum / stride) *
                     2);
    triangles.reserve(static_cast<size_t>(referenceMesh.PolygonNum / stride));
    for (int i = 0; i < referenceMesh.PolygonNum; i += stride) {
        const MV1_REF_POLYGON& polygon = referenceMesh.Polygons[i];
        ExportTriangle triangle{};
        int red = 0;
        int green = 0;
        int blue = 0;
        bool isValid = true;
        for (int corner = 0; corner < 3; ++corner) {
            const int sourceIndex = polygon.VIndex[corner];
            if (sourceIndex < 0 ||
                sourceIndex >= referenceMesh.VertexNum) {
                isValid = false;
                break;
            }
            const auto found = remappedIndex.find(sourceIndex);
            if (found == remappedIndex.end()) {
                const int newIndex = static_cast<int>(vertices.size());
                remappedIndex.emplace(sourceIndex, newIndex);
                vertices.push_back(
                    referenceMesh.Vertexs[sourceIndex].Position);
                triangle.indices[corner] = newIndex;
            } else {
                triangle.indices[corner] = found->second;
            }
            // 頂点カラーが無いメッシュでは、マテリアルの
            // ディフューズカラーがここへ入る。
            const COLOR_U8 color =
                referenceMesh.Vertexs[sourceIndex].DiffuseColor;
            red += color.r;
            green += color.g;
            blue += color.b;
        }
        if (!isValid) {
            continue;
        }
        triangle.red = red / 3;
        triangle.green = green / 3;
        triangle.blue = blue / 3;
        triangles.push_back(triangle);
    }
    if (triangles.empty()) {
        cleanup();
        return FinishGeneration(request.outputPath, 5,
                                "no valid triangles");
    }

    // 形状の規模が分かるよう、メッシュ構成の数も併せて書き出す。
    const int meshCount = std::max(0, MV1GetMeshNum(modelHandle));
    int meshTriangleListCount = 0;
    for (int i = 0; i < meshCount; ++i) {
        meshTriangleListCount +=
            std::max(0, MV1GetMeshTListNum(modelHandle, i));
    }
    const int triangleListCount =
        std::max(0, MV1GetTriangleListNum(modelHandle));
    int triangleListVertexCount = 0;
    for (int i = 0; i < triangleListCount; ++i) {
        triangleListVertexCount +=
            std::max(0, MV1GetTriangleListVertexNum(modelHandle, i));
    }

    std::error_code error;
    const std::filesystem::path outputPath(request.outputPath);
    if (outputPath.has_parent_path()) {
        std::filesystem::create_directories(outputPath.parent_path(), error);
    }
    std::ofstream output(request.outputPath, std::ios::binary);
    if (!output) {
        cleanup();
        return FinishGeneration(request.outputPath, 6,
                                "output file open failed: " +
                                    request.outputPath);
    }
    output << "{\"version\":1";
    output << ",\"meshCount\":" << meshCount;
    output << ",\"meshTriangleListCount\":" << meshTriangleListCount;
    output << ",\"triangleListCount\":" << triangleListCount;
    output << ",\"triangleListVertexCount\":" << triangleListVertexCount;
    output << ",\"sourceTriangleCount\":" << referenceMesh.PolygonNum;
    output << ",\"bounds\":{\"min\":[" << std::fixed << std::setprecision(4)
           << referenceMesh.MinPosition.x << ','
           << referenceMesh.MinPosition.y << ','
           << referenceMesh.MinPosition.z << "],\"max\":["
           << referenceMesh.MaxPosition.x << ','
           << referenceMesh.MaxPosition.y << ','
           << referenceMesh.MaxPosition.z << "]}";
    output << ",\"vertices\":[";
    for (size_t i = 0; i < vertices.size(); ++i) {
        if (i != 0) {
            output << ',';
        }
        output << '[' << vertices[i].x << ',' << vertices[i].y << ','
               << vertices[i].z << ']';
    }
    output << "],\"triangles\":[";
    for (size_t i = 0; i < triangles.size(); ++i) {
        if (i != 0) {
            output << ',';
        }
        const ExportTriangle& triangle = triangles[i];
        output << '[' << triangle.indices[0] << ',' << triangle.indices[1]
               << ',' << triangle.indices[2] << ',' << triangle.red << ','
               << triangle.green << ',' << triangle.blue << ']';
    }
    output << "]}\n";
    const bool isWritten = static_cast<bool>(output);
    output.close();
    cleanup();
    if (!isWritten) {
        return FinishGeneration(request.outputPath, 7,
                                "output file write failed: " +
                                    request.outputPath);
    }
    return FinishGeneration(request.outputPath, 0, "model mesh exported");
}
