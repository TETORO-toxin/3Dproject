/// @file AnimationAttach.cpp
/// @brief アニメーションのボーン照合とルート移動の正規化。

#include "AnimationAttach.h"

#include <algorithm>
#include <cmath>

#include "ModelBounds.h"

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

/// @brief フレームのモデル空間行列を親をたどって合成する。
/// @details MV1GetFrameLocalWorldMatrixはモデル自体の位置・拡大率を
///          含む場合があるため、単位比の測定には使わない。親の
///          ローカル行列だけを合成し、モデル空間の姿勢を取り出す。
MATRIX FrameModelSpaceMatrix(int modelHandle, int frameIndex)
{
    MATRIX matrix = MV1GetFrameLocalMatrix(modelHandle, frameIndex);
    int parentIndex = MV1GetFrameParent(modelHandle, frameIndex);
    // 壊れた階層で無限にたどらないよう深さに上限を付ける。
    for (int depth = 0; parentIndex != -1 && depth < 64; ++depth) {
        matrix = MMult(matrix,
                       MV1GetFrameLocalMatrix(modelHandle, parentIndex));
        parentIndex = MV1GetFrameParent(modelHandle, parentIndex);
    }
    return matrix;
}

/// @brief 行列の基底ベクトルの平均長（スケール成分）を取り出す。
float MatrixBasisScale(const MATRIX& matrix)
{
    const float lengthX = std::sqrt(matrix.m[0][0] * matrix.m[0][0] +
                                    matrix.m[0][1] * matrix.m[0][1] +
                                    matrix.m[0][2] * matrix.m[0][2]);
    const float lengthY = std::sqrt(matrix.m[1][0] * matrix.m[1][0] +
                                    matrix.m[1][1] * matrix.m[1][1] +
                                    matrix.m[1][2] * matrix.m[1][2]);
    const float lengthZ = std::sqrt(matrix.m[2][0] * matrix.m[2][0] +
                                    matrix.m[2][1] * matrix.m[2][1] +
                                    matrix.m[2][2] * matrix.m[2][2]);
    return (lengthX + lengthY + lengthZ) / 3.0f;
}

/// @brief スケルトンの大きさの目安を求める。
/// @details 原点から腰までの距離は、骨の長さの単位とルート
///          フレームのスケールの両方を含む。横倒しモデルでも
///          距離そのものは変わらない。腰が原点付近にあるモデル
///          では基底スケールへ落とす。
float SkeletonSizeEstimate(int modelHandle, int hipsFrameIndex)
{
    const MATRIX matrix =
        FrameModelSpaceMatrix(modelHandle, hipsFrameIndex);
    const VECTOR translation =
        VGet(matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
    const float distance = VSize(translation);
    if (std::isfinite(distance) && distance > 0.001f) {
        return distance;
    }
    const float basisScale = MatrixBasisScale(matrix);
    return std::isfinite(basisScale) ? basisScale : 0.0f;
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
    // アニメーション側スケルトンの単位が本体と大きく違う場合、
    // アタッチしただけで骨の長さがその倍率で置き換わり、Scale
    // 設定に関わらずモデルが巨大化（または極小化）する。装着前と
    // 同じ大きさで描けるよう、単位比の逆数を補正として持つ。
    // 体格差程度の比では既存の見た目を変えないため補正しない。
    if (match.baseHipsFrameIndex != -1 &&
        animationHipsFrameIndex != -1) {
        const float baseSkeletonSize = SkeletonSizeEstimate(
            baseModelHandle, match.baseHipsFrameIndex);
        const float animationSkeletonSize = SkeletonSizeEstimate(
            animationModelHandle, animationHipsFrameIndex);
        if (baseSkeletonSize > 0.001f &&
            animationSkeletonSize > 0.001f) {
            const float ratio = baseSkeletonSize / animationSkeletonSize;
            if (std::isfinite(ratio) && (ratio < 0.25f || ratio > 4.0f)) {
                match.animationScaleCorrection =
                    std::clamp(ratio, 0.0001f, 10000.0f);
            }
        }
    }
    return match;
}

VECTOR CalculateRootMotionRawDeviation(int baseModelHandle,
                                       const AnimationBoneMatch& match,
                                       float modelScale,
                                       float modelYawRadians,
                                       float modelPitchRadians,
                                       float modelRollRadians)
{
    if (baseModelHandle == -1 || match.baseHipsFrameIndex == -1 ||
        modelScale <= 0.0f) {
        return VGet(0.0f, 0.0f, 0.0f);
    }
    const VECTOR currentPosition =
        FrameLocalPosition(baseModelHandle, match.baseHipsFrameIndex);
    const VECTOR deviation = VSub(currentPosition, match.baseHipsRestPosition);
    VECTOR rawLocal = VGet(deviation.x,
                           deviation.y * match.hipsHeightRatio,
                           deviation.z);
    rawLocal = VScale(rawLocal, modelScale);
    // 横倒し補正でモデル空間の軸が入れ替わるため、ヨーの前に回す。
    rawLocal = ModelBounds::RotateCorrectionPoint(
        rawLocal, modelPitchRadians, modelRollRadians);
    const float cosine = std::cos(modelYawRadians);
    const float sine = std::sin(modelYawRadians);
    return VGet(ClampCorrection(rawLocal.x * cosine +
                                rawLocal.z * sine),
                ClampCorrection(rawLocal.y),
                ClampCorrection(-rawLocal.x * sine +
                                rawLocal.z * cosine));
}

VECTOR CalculateRootMotionCorrection(int baseModelHandle,
                                     const AnimationBoneMatch& match,
                                     float modelScale,
                                     float modelYawRadians,
                                     bool isVerticalRootMotion,
                                     float modelPitchRadians,
                                     float modelRollRadians)
{
    if (baseModelHandle == -1 || match.baseHipsFrameIndex == -1 ||
        modelScale <= 0.0f) {
        return VGet(0.0f, 0.0f, 0.0f);
    }
    const VECTOR currentPosition =
        FrameLocalPosition(baseModelHandle, match.baseHipsFrameIndex);
    const VECTOR deviation = VSub(currentPosition, match.baseHipsRestPosition);
    // 上下動は腰高さ比で正規化した分だけ残し、残りを打ち消す。
    // 垂直ルートモーション有効時は位置側で動かすため全て打ち消す。
    // 水平移動は描画から全て差し引く（位置側で加算する分と相殺）。
    VECTOR correctionLocal = VGet(
        -deviation.x,
        isVerticalRootMotion
            ? -deviation.y
            : deviation.y * match.hipsHeightRatio - deviation.y,
        -deviation.z);
    correctionLocal = VScale(correctionLocal, modelScale);
    // 横倒し補正でモデル空間の軸が入れ替わるため、ヨーの前に回す。
    correctionLocal = ModelBounds::RotateCorrectionPoint(
        correctionLocal, modelPitchRadians, modelRollRadians);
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

void RootMotionTracker::Reset()
{
    hasPrevious_ = false;
    previousRaw_ = VGet(0.0f, 0.0f, 0.0f);
    loopStartRaw_ = VGet(0.0f, 0.0f, 0.0f);
    lastRawDelta_ = VGet(0.0f, 0.0f, 0.0f);
    previousClipTimeSeconds_ = 0.0f;
    lastDelta_ = VGet(0.0f, 0.0f, 0.0f);
    totalDelta_ = VGet(0.0f, 0.0f, 0.0f);
    isEnabled_ = false;
}

VECTOR RootMotionTracker::Update(const VECTOR& rawDeviation,
                                 float clipTimeSeconds, bool isLooping,
                                 float blendRate, bool isEnabled,
                                 bool isVerticalEnabled, float scale)
{
    lastDelta_ = VGet(0.0f, 0.0f, 0.0f);
    isEnabled_ = isEnabled;
    const bool isFirstFrame = !hasPrevious_;
    const bool isBlending = blendRate < 0.999f;
    if (isFirstFrame || !isEnabled || isBlending) {
        // 無効・ブレンド中は基準だけ追従させる。途中で有効化したり
        // 遷移が終わったりした瞬間に、溜まった分が飛ばない。
        // ブレンド中の腰位置は2クリップの混ざり物であり、その差分を
        // 位置へ入れると遷移のたびに前後へずれるため使わない。
        if (isFirstFrame ||
            (isLooping && clipTimeSeconds < previousClipTimeSeconds_)) {
            loopStartRaw_ = rawDeviation;
        }
        previousRaw_ = rawDeviation;
        previousClipTimeSeconds_ = clipTimeSeconds;
        lastRawDelta_ = VGet(0.0f, 0.0f, 0.0f);
        hasPrevious_ = true;
        return lastDelta_;
    }

    VECTOR delta = VSub(rawDeviation, previousRaw_);
    const bool isLoopWrap =
        isLooping && clipTimeSeconds < previousClipTimeSeconds_ - 0.0001f;
    if (isLoopWrap) {
        // 巻き戻しで開始位置へ戻る跳びは移動ではない。前フレームから
        // ループ末尾までの分を直近の差分で推定し、開始位置から
        // 今フレームまでの分と合わせて数える。
        delta = VAdd(lastRawDelta_, VSub(rawDeviation, loopStartRaw_));
    }
    lastRawDelta_ = isLoopWrap ? lastRawDelta_ : delta;
    previousRaw_ = rawDeviation;
    previousClipTimeSeconds_ = clipTimeSeconds;

    // 単位違いやモデル差し替え等で差分が異常に大きい場合は、
    // 飛ばさずに基準を取り直す。
    constexpr float kMaxDeltaPerFrame = 1.5f;
    if (!std::isfinite(delta.x) || !std::isfinite(delta.y) ||
        !std::isfinite(delta.z) ||
        std::abs(delta.x) > kMaxDeltaPerFrame ||
        std::abs(delta.y) > kMaxDeltaPerFrame ||
        std::abs(delta.z) > kMaxDeltaPerFrame) {
        return lastDelta_;
    }
    if (!isVerticalEnabled) {
        delta.y = 0.0f;
    }
    delta = VScale(delta, std::clamp(scale, 0.0f, 5.0f));
    lastDelta_ = delta;
    totalDelta_ = VAdd(totalDelta_, delta);
    return delta;
}
