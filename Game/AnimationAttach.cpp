/// @file AnimationAttach.cpp
/// @brief アニメーションのボーン照合とルート移動の正規化。

#include "AnimationAttach.h"

#include <algorithm>
#include <cmath>

namespace {

/// @brief 主要ボーンの候補名。Mixamo、VRM、一般的な英語名、MMD名を含む。
/// @details アニメーション側に見つかった名前が本体にもあるかで照合する。
///          別リグ（例: mixamorig:Hips と J_Bip_C_Hips）では名前が
///          一致しないため、一致数が少なくなる。
constexpr const char* kBoneNameCandidates[] = {
    // 腰・背骨・胸・首・頭
    "mixamorig:Hips", "Hips", "J_Bip_C_Hips", "Pelvis", "腰",
    "mixamorig:Spine", "Spine", "J_Bip_C_Spine", "上半身",
    "mixamorig:Spine1", "Spine1", "Chest", "J_Bip_C_Chest", "上半身2",
    "mixamorig:Spine2", "Spine2", "UpperChest", "J_Bip_C_UpperChest",
    "mixamorig:Neck", "Neck", "J_Bip_C_Neck", "首",
    "mixamorig:Head", "Head", "J_Bip_C_Head", "頭",
    // 肩・腕・手（左）
    "mixamorig:LeftShoulder", "LeftShoulder", "J_Bip_L_Shoulder", "左肩",
    "mixamorig:LeftArm", "LeftArm", "LeftUpperArm", "J_Bip_L_UpperArm",
    "左腕",
    "mixamorig:LeftForeArm", "LeftForeArm", "LeftLowerArm",
    "J_Bip_L_LowerArm", "左ひじ",
    "mixamorig:LeftHand", "LeftHand", "J_Bip_L_Hand", "左手首",
    // 肩・腕・手（右）
    "mixamorig:RightShoulder", "RightShoulder", "J_Bip_R_Shoulder", "右肩",
    "mixamorig:RightArm", "RightArm", "RightUpperArm", "J_Bip_R_UpperArm",
    "右腕",
    "mixamorig:RightForeArm", "RightForeArm", "RightLowerArm",
    "J_Bip_R_LowerArm", "右ひじ",
    "mixamorig:RightHand", "RightHand", "J_Bip_R_Hand", "右手首",
    // 脚・足（左）
    "mixamorig:LeftUpLeg", "LeftUpLeg", "LeftUpperLeg", "LeftThigh",
    "J_Bip_L_UpperLeg", "左足",
    "mixamorig:LeftLeg", "LeftLeg", "LeftLowerLeg", "LeftShin",
    "J_Bip_L_LowerLeg", "左ひざ",
    "mixamorig:LeftFoot", "LeftFoot", "J_Bip_L_Foot", "左足首",
    "mixamorig:LeftToeBase", "LeftToeBase", "LeftToe", "J_Bip_L_ToeBase",
    "左つま先",
    // 脚・足（右）
    "mixamorig:RightUpLeg", "RightUpLeg", "RightUpperLeg", "RightThigh",
    "J_Bip_R_UpperLeg", "右足",
    "mixamorig:RightLeg", "RightLeg", "RightLowerLeg", "RightShin",
    "J_Bip_R_LowerLeg", "右ひざ",
    "mixamorig:RightFoot", "RightFoot", "J_Bip_R_Foot", "右足首",
    "mixamorig:RightToeBase", "RightToeBase", "RightToe", "J_Bip_R_ToeBase",
    "右つま先",
};

/// @brief 腰ボーンの候補名。先に見つかったものを腰として使う。
constexpr const char* kHipsNameCandidates[] = {
    "mixamorig:Hips", "Hips", "J_Bip_C_Hips", "Pelvis", "腰",
    "mixamorig:Spine", "Spine", "J_Bip_C_Spine",
};

/// @brief フレームのローカル行列から平行移動成分を取り出す。
VECTOR FrameLocalPosition(int modelHandle, int frameIndex)
{
    const MATRIX matrix = MV1GetFrameLocalMatrix(modelHandle, frameIndex);
    return VGet(matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
}

/// @brief 腰フレームを探し、その静止位置を返す。無ければ-1。
int FindHipsFrame(int modelHandle, VECTOR& restPosition)
{
    for (const char* name : kHipsNameCandidates) {
        const int frameIndex = MV1SearchFrame(modelHandle, name);
        if (frameIndex != -1) {
            restPosition = FrameLocalPosition(modelHandle, frameIndex);
            return frameIndex;
        }
    }
    return -1;
}

/// @brief 補正量の上限（m）。異常な値でモデルが飛ばないようにする。
constexpr float kMaxCorrection = 2.5f;

float ClampCorrection(float value)
{
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    return std::clamp(value, -kMaxCorrection, kMaxCorrection);
}

} // namespace

AnimationBoneMatch EvaluateAnimationBoneMatch(int baseModelHandle,
                                              int animationModelHandle)
{
    AnimationBoneMatch match;
    if (baseModelHandle == -1 || animationModelHandle == -1) {
        match.isUsable = false;
        return match;
    }
    for (const char* name : kBoneNameCandidates) {
        if (MV1SearchFrame(animationModelHandle, name) == -1) {
            continue;
        }
        ++match.totalCount;
        if (MV1SearchFrame(baseModelHandle, name) != -1) {
            ++match.matchedCount;
        }
    }
    // 主要ボーンが4つ以上見つかり、半数未満しか一致しない場合は
    // 別リグとみなす。名前が分からないモデル（totalCountが小さい）は
    // 従来どおり使い、既存アニメーションを壊さない。
    match.isUsable = match.totalCount < 4 ||
                     match.matchedCount * 2 >= match.totalCount;

    VECTOR animationHipsRestPosition = VGet(0.0f, 0.0f, 0.0f);
    match.baseHipsFrameIndex =
        FindHipsFrame(baseModelHandle, match.baseHipsRestPosition);
    const int animationHipsFrameIndex =
        FindHipsFrame(animationModelHandle, animationHipsRestPosition);
    if (match.baseHipsFrameIndex != -1 && animationHipsFrameIndex != -1 &&
        std::abs(animationHipsRestPosition.y) > 0.001f &&
        std::abs(match.baseHipsRestPosition.y) > 0.001f) {
        match.hipsHeightRatio = std::clamp(
            match.baseHipsRestPosition.y / animationHipsRestPosition.y,
            0.001f, 1000.0f);
    }
    return match;
}

VECTOR CalculateRootMotionCorrection(int baseModelHandle,
                                     const AnimationBoneMatch& match,
                                     float modelScale,
                                     float modelYawRadians)
{
    if (baseModelHandle == -1 || match.baseHipsFrameIndex == -1 ||
        modelScale <= 0.0f) {
        return VGet(0.0f, 0.0f, 0.0f);
    }
    const VECTOR currentPosition =
        FrameLocalPosition(baseModelHandle, match.baseHipsFrameIndex);
    const VECTOR deviation = VSub(currentPosition, match.baseHipsRestPosition);
    // 上下動は腰高さ比で正規化した分だけ残し、残りを打ち消す。
    // 水平移動はその場再生として全て打ち消す。
    VECTOR correctionLocal = VGet(
        -deviation.x,
        deviation.y * match.hipsHeightRatio - deviation.y,
        -deviation.z);
    correctionLocal = VScale(correctionLocal, modelScale);
    // モデルのヨー回転に合わせてワールド座標へ回す。
    const float cosine = std::cos(modelYawRadians);
    const float sine = std::sin(modelYawRadians);
    return VGet(ClampCorrection(correctionLocal.x * cosine +
                                correctionLocal.z * sine),
                ClampCorrection(correctionLocal.y),
                ClampCorrection(-correctionLocal.x * sine +
                                correctionLocal.z * cosine));
}

VECTOR SmoothRootMotionCorrection(const VECTOR& current,
                                  const VECTOR& target,
                                  float deltaTime)
{
    // 1フレームで飛ばないよう指数追従にし、小さな揺れは切り捨てる。
    const float rate = std::clamp(deltaTime * 12.0f, 0.0f, 1.0f);
    VECTOR result = VAdd(current, VScale(VSub(target, current), rate));
    const auto applyDeadband = [](float value, float targetValue) {
        return std::abs(value - targetValue) < 0.0005f ? targetValue : value;
    };
    result.x = applyDeadband(result.x, target.x);
    result.y = applyDeadband(result.y, target.y);
    result.z = applyDeadband(result.z, target.z);
    return result;
}
