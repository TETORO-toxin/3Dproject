/// @file SpringBone.cpp
/// @brief 揺れものチェーンの解決、物理更新、フレーム回転への反映。

#include "SpringBone.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "../Sys/TuningConfig.h"
#include "ModelBounds.h"

namespace {

constexpr int kMaxChains = 64;
constexpr int kMaxJointsPerChain = 32;
constexpr int kMaxCollidersPerChain = 16;
constexpr float kFixedStepSeconds = 1.0f / 60.0f;
constexpr int kMaxStepsPerFrame = 3;
constexpr float kStopDistance = 45.0f;   ///< これより遠いと停止する。
constexpr float kHalfRateDistance = 25.0f; ///< これより遠いと30Hz更新。
constexpr float kWarpDistance = 3.0f;    ///< 1フレームでこれだけ跳んだらリセット。

struct Quaternion {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

SpringVector3 Cross(const SpringVector3& a, const SpringVector3& b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}

float Dot(const SpringVector3& a, const SpringVector3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

/// @brief 単位ベクトルfromをtoへ回すクォータニオン。
Quaternion RotationBetween(const SpringVector3& from, const SpringVector3& to)
{
    const float cosine = std::clamp(Dot(from, to), -1.0f, 1.0f);
    if (cosine > 0.999999f) {
        return {};
    }
    if (cosine < -0.999999f) {
        SpringVector3 axis = Cross(from, SpringVector3{1.0f, 0.0f, 0.0f});
        if (SpringLength(axis) < 0.001f) {
            axis = Cross(from, SpringVector3{0.0f, 1.0f, 0.0f});
        }
        axis = SpringNormalize(axis, SpringVector3{1.0f, 0.0f, 0.0f});
        return {axis.x, axis.y, axis.z, 0.0f};
    }
    const SpringVector3 axis = Cross(from, to);
    Quaternion result{axis.x, axis.y, axis.z, 1.0f + cosine};
    const float length = std::sqrt(result.x * result.x + result.y * result.y +
                                   result.z * result.z + result.w * result.w);
    result.x /= length;
    result.y /= length;
    result.z /= length;
    result.w /= length;
    return result;
}

/// @brief クォータニオンの合成。aの回転のあとにbの回転を適用する。
Quaternion Multiply(const Quaternion& a, const Quaternion& b)
{
    // 行ベクトル規約では、aの回転のあとにbの回転が掛かる合成を返す。
    return {b.w * a.x + b.x * a.w + b.y * a.z - b.z * a.y,
            b.w * a.y - b.x * a.z + b.y * a.w + b.z * a.x,
            b.w * a.z + b.x * a.y - b.y * a.x + b.z * a.w,
            b.w * a.w - b.x * a.x - b.y * a.y - b.z * a.z};
}

Quaternion Conjugate(const Quaternion& value)
{
    return {-value.x, -value.y, -value.z, value.w};
}

/// @brief 行ベクトル規約（DxLib）の回転行列へ変換する。
MATRIX ToMatrix(const Quaternion& q)
{
    MATRIX result = MGetIdent();
    const float xx = q.x * q.x;
    const float yy = q.y * q.y;
    const float zz = q.z * q.z;
    const float xy = q.x * q.y;
    const float xz = q.x * q.z;
    const float yz = q.y * q.z;
    const float wx = q.w * q.x;
    const float wy = q.w * q.y;
    const float wz = q.w * q.z;
    result.m[0][0] = 1.0f - 2.0f * (yy + zz);
    result.m[0][1] = 2.0f * (xy + wz);
    result.m[0][2] = 2.0f * (xz - wy);
    result.m[1][0] = 2.0f * (xy - wz);
    result.m[1][1] = 1.0f - 2.0f * (xx + zz);
    result.m[1][2] = 2.0f * (yz + wx);
    result.m[2][0] = 2.0f * (xz + wy);
    result.m[2][1] = 2.0f * (yz - wx);
    result.m[2][2] = 1.0f - 2.0f * (xx + yy);
    return result;
}

/// @brief ワールド行列から回転だけを取り出しクォータニオンにする。
Quaternion RotationFromMatrix(const MATRIX& matrix)
{
    // 行を正規化して倍率を取り除く。
    float m[3][3];
    for (int row = 0; row < 3; ++row) {
        const float length = std::sqrt(matrix.m[row][0] * matrix.m[row][0] +
                                       matrix.m[row][1] * matrix.m[row][1] +
                                       matrix.m[row][2] * matrix.m[row][2]);
        const float inverse = length > 0.000001f ? 1.0f / length : 0.0f;
        for (int column = 0; column < 3; ++column) {
            m[row][column] = matrix.m[row][column] * inverse;
        }
    }
    Quaternion result;
    const float trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        result.w = 0.25f * s;
        result.x = (m[1][2] - m[2][1]) / s;
        result.y = (m[2][0] - m[0][2]) / s;
        result.z = (m[0][1] - m[1][0]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        const float s = std::sqrt(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
        result.w = (m[1][2] - m[2][1]) / s;
        result.x = 0.25f * s;
        result.y = (m[0][1] + m[1][0]) / s;
        result.z = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        const float s = std::sqrt(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
        result.w = (m[2][0] - m[0][2]) / s;
        result.x = (m[0][1] + m[1][0]) / s;
        result.y = 0.25f * s;
        result.z = (m[1][2] + m[2][1]) / s;
    } else {
        const float s = std::sqrt(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
        result.w = (m[0][1] - m[1][0]) / s;
        result.x = (m[0][2] + m[2][0]) / s;
        result.y = (m[1][2] + m[2][1]) / s;
        result.z = 0.25f * s;
    }
    const float length = std::sqrt(result.x * result.x + result.y * result.y +
                                   result.z * result.z + result.w * result.w);
    if (length > 0.000001f) {
        result.x /= length;
        result.y /= length;
        result.z /= length;
        result.w /= length;
    }
    return result;
}

SpringVector3 TranslationOf(const MATRIX& matrix)
{
    return {matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]};
}

SpringVector3 TransformPoint(const SpringVector3& point, const MATRIX& matrix)
{
    return {point.x * matrix.m[0][0] + point.y * matrix.m[1][0] +
                point.z * matrix.m[2][0] + matrix.m[3][0],
            point.x * matrix.m[0][1] + point.y * matrix.m[1][1] +
                point.z * matrix.m[2][1] + matrix.m[3][1],
            point.x * matrix.m[0][2] + point.y * matrix.m[1][2] +
                point.z * matrix.m[2][2] + matrix.m[3][2]};
}

/// @brief 設定の構成と数値から署名を作る。確保なしで毎フレーム比較できる。
unsigned long long SignatureOf(const SpringBonesTuning& tuning)
{
    unsigned long long hash = 1469598103934665603ull;
    const auto mix = [&hash](unsigned long long value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    mix(tuning.enabled ? 1ull : 0ull);
    for (const float value : {tuning.motionSmoothness, tuning.tipFollow}) {
        unsigned int bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        mix(bits);
    }
    mix(tuning.chains.size());
    for (const SpringBoneChainTuning& chain : tuning.chains) {
        for (const std::string& bone : chain.bones) {
            for (const char character : bone) {
                mix(static_cast<unsigned char>(character));
            }
            mix(0xffull);
        }
        const float values[] = {chain.stiffness, chain.dragPower,
                                chain.gravityPower, chain.hitRadius,
                                chain.angleLimitDegrees};
        for (const float value : values) {
            unsigned int bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            mix(bits);
        }
        mix(chain.colliders.size());
        for (const SpringBoneColliderTuning& collider : chain.colliders) {
            for (const char character : collider.bone) {
                mix(static_cast<unsigned char>(character));
            }
        }
    }
    return hash;
}

} // namespace

void SpringBoneSystem::Initialize(int modelHandle,
                                  const SpringBonesTuning& tuning)
{
    chains_.clear();
    signature_ = SignatureOf(tuning);
    resetRequested_ = true;
    hasLastRootPosition_ = false;
    if (modelHandle == -1 || !tuning.enabled) {
        return;
    }
    for (const SpringBoneChainTuning& chainTuning : tuning.chains) {
        if (static_cast<int>(chains_.size()) >= kMaxChains) {
            break;
        }
        Chain chain;
        bool isValid = true;
        for (const std::string& boneName : chainTuning.bones) {
            if (static_cast<int>(chain.joints.size()) >=
                kMaxJointsPerChain) {
                break;
            }
            const int frameIndex =
                MV1SearchFrame(modelHandle, boneName.c_str());
            if (frameIndex == -1) {
                // 見つからないボーンがあるチェーンだけ無効化する。
                isValid = false;
                break;
            }
            Joint joint;
            joint.frameIndex = frameIndex;
            chain.joints.push_back(joint);
        }
        if (!isValid || chain.joints.empty()) {
            continue;
        }
        for (const SpringBoneColliderTuning& colliderTuning :
             chainTuning.colliders) {
            if (static_cast<int>(chain.colliders.size()) >=
                kMaxCollidersPerChain) {
                break;
            }
            const int frameIndex =
                MV1SearchFrame(modelHandle, colliderTuning.bone.c_str());
            if (frameIndex == -1) {
                continue;
            }
            Collider collider;
            collider.frameIndex = frameIndex;
            collider.offset = {colliderTuning.offset.x,
                               colliderTuning.offset.y,
                               colliderTuning.offset.z};
            collider.radius = colliderTuning.radius;
            chain.colliders.push_back(collider);
        }
        // 先端の遅れ: 長いチェーンほど全体を少し柔らかくし、
        // 先端が遅れてついてくる見た目にする。個別チェーンの
        // 一括・グループ調整値はそのまま土台にする。
        const float tipSoftening =
            1.0f - 0.35f * std::clamp(tuning.tipFollow, 0.0f, 1.0f) *
                       std::min(1.0f, static_cast<float>(
                                          chain.joints.size()) / 6.0f);
        chain.parameters.stiffness = chainTuning.stiffness * tipSoftening;
        chain.parameters.dragPower = std::min(
            0.95f, chainTuning.dragPower +
                       0.15f * std::clamp(tuning.tipFollow, 0.0f, 1.0f));
        chain.parameters.motionSmoothness =
            std::clamp(tuning.motionSmoothness, 0.0f, 1.0f);
        chain.parameters.gravityPower = chainTuning.gravityPower;
        chain.parameters.gravityDirection = {
            chainTuning.gravityDirection.x, chainTuning.gravityDirection.y,
            chainTuning.gravityDirection.z};
        chain.parameters.hitRadius = chainTuning.hitRadius;
        chain.parameters.angleLimitRadians =
            chainTuning.angleLimitDegrees * 3.14159265f / 180.0f;
        chains_.push_back(std::move(chain));
    }
}

void SpringBoneSystem::Update(int modelHandle,
                              const SpringBonesTuning& tuning,
                              float deltaTime,
                              const VECTOR& modelPosition,
                              float modelYawRadians,
                              float modelScale,
                              float distanceToCamera,
                              float modelPitchRadians,
                              float modelRollRadians)
{
    if (modelHandle == -1 || !tuning.enabled || tuning.chains.empty()) {
        if (!chains_.empty()) {
            chains_.clear();
            signature_ = 0;
        }
        return;
    }
    if (signature_ != SignatureOf(tuning)) {
        Initialize(modelHandle, tuning);
    }
    if (chains_.empty()) {
        return;
    }
    // 描画と同じモデル変換を先に反映し、フレームのワールド座標を取る。
    // 横倒し補正も描画と同じ順序で掛けないと、揺れものだけずれる。
    MV1SetMatrix(modelHandle, ModelBounds::ComposeModelMatrix(
                                  modelPosition, modelScale,
                                  modelPitchRadians, modelYawRadians,
                                  modelRollRadians));
    for (Chain& chain : chains_) {
        for (Joint& joint : chain.joints) {
            MV1ResetFrameUserLocalMatrix(modelHandle, joint.frameIndex);
        }
    }
    if (distanceToCamera > kStopDistance) {
        // 遠距離ではアニメーションどおりの姿勢のまま停止する。
        resetRequested_ = true;
        return;
    }
    updateTimer_ += deltaTime;
    const float interval =
        distanceToCamera > kHalfRateDistance ? (1.0f / 30.0f) : 0.0f;
    if (updateTimer_ < interval) {
        return;
    }
    const float elapsed = std::min(updateTimer_, 0.1f);
    updateTimer_ = 0.0f;
    accumulator_ = std::min(accumulator_ + elapsed,
                            kFixedStepSeconds * kMaxStepsPerFrame);
    int stepCount = 0;
    while (accumulator_ >= kFixedStepSeconds &&
           stepCount < kMaxStepsPerFrame) {
        accumulator_ -= kFixedStepSeconds;
        ++stepCount;
    }
    if (stepCount == 0 && !resetRequested_) {
        stepCount = 1;
    }

    const float unitToWorld = tuning.unitScale * modelScale;
    // 固定上限の作業配列。毎フレームの確保を避ける。
    std::array<SpringVector3, kMaxJointsPerChain> jointPositions;
    std::array<SpringVector3, kMaxJointsPerChain> restTails;
    std::array<MATRIX, kMaxJointsPerChain> localMatrices;
    std::array<Quaternion, kMaxJointsPerChain> parentRotations;
    std::array<SpringColliderSphere, kMaxCollidersPerChain> colliderSpheres;

    for (Chain& chain : chains_) {
        const int jointCount = static_cast<int>(chain.joints.size());
        for (int i = 0; i < jointCount; ++i) {
            const int frameIndex = chain.joints[i].frameIndex;
            jointPositions[i] = TranslationOf(
                MV1GetFrameLocalWorldMatrix(modelHandle, frameIndex));
            localMatrices[i] =
                MV1GetFrameLocalMatrix(modelHandle, frameIndex);
            const int parentIndex = MV1GetFrameParent(modelHandle, frameIndex);
            parentRotations[i] =
                parentIndex == -1
                    ? Quaternion{}
                    : RotationFromMatrix(MV1GetFrameLocalWorldMatrix(
                          modelHandle, parentIndex));
        }
        for (int i = 0; i < jointCount; ++i) {
            if (i + 1 < jointCount) {
                restTails[i] = jointPositions[i + 1];
            } else if (i > 0) {
                restTails[i] =
                    jointPositions[i] +
                    (jointPositions[i] - jointPositions[i - 1]);
            } else {
                restTails[i] = jointPositions[i] +
                               SpringVector3{0.0f, -0.1f, 0.0f};
            }
            const float length =
                SpringLength(restTails[i] - jointPositions[i]);
            if (length > 0.0001f) {
                chain.joints[i].simulation.restLength = length;
            }
        }
        int colliderCount = 0;
        for (const Collider& collider : chain.colliders) {
            const MATRIX worldMatrix =
                MV1GetFrameLocalWorldMatrix(modelHandle, collider.frameIndex);
            colliderSpheres[colliderCount].center = TransformPoint(
                collider.offset * tuning.unitScale, worldMatrix);
            colliderSpheres[colliderCount].radius =
                collider.radius * unitToWorld;
            ++colliderCount;
        }
        SpringJointParameters parameters = chain.parameters;
        parameters.hitRadius *= unitToWorld;

        const bool warped =
            hasLastRootPosition_ &&
            SpringLength(jointPositions[0] - lastRootPosition_) >
                kWarpDistance;
        lastRootPosition_ = jointPositions[0];
        hasLastRootPosition_ = true;
        if (resetRequested_ || warped) {
            for (int i = 0; i < jointCount; ++i) {
                chain.joints[i].simulation.Reset(restTails[i]);
            }
        } else {
            for (int step = 0; step < stepCount; ++step) {
                for (int i = 0; i < jointCount; ++i) {
                    // 根元はアニメーション位置、以降は前の関節の
                    // シミュレーション結果を根元としてつなげる。
                    const SpringVector3 base =
                        i == 0 ? jointPositions[0]
                               : chain.joints[i - 1].simulation.current;
                    const SpringVector3 restTail =
                        base + (restTails[i] - jointPositions[i]);
                    chain.joints[i].simulation.Step(
                        base, restTail, parameters, colliderSpheres.data(),
                        colliderCount, kFixedStepSeconds);
                }
            }
        }
        // 根元から先端へ回転を反映する。親の揺れ回転も引き継ぐ。
        Quaternion accumulated;
        for (int i = 0; i < jointCount; ++i) {
            const SpringVector3 base =
                i == 0 ? jointPositions[0]
                       : chain.joints[i - 1].simulation.current;
            const SpringVector3 restDirection = SpringNormalize(
                restTails[i] - jointPositions[i],
                SpringVector3{0.0f, -1.0f, 0.0f});
            const SpringVector3 simulatedDirection = SpringNormalize(
                chain.joints[i].simulation.current - base, restDirection);
            const Quaternion worldRotation =
                RotationBetween(restDirection, simulatedDirection);
            // ワールド回転を親フレーム基準へ変換する。
            const Quaternion parentRotation =
                Multiply(parentRotations[i], accumulated);
            const Quaternion localRotation = Multiply(
                Multiply(parentRotation, worldRotation),
                Conjugate(parentRotation));
            MATRIX rotation = ToMatrix(localRotation);
            // 関節位置を中心に回すための平行移動補正。
            const SpringVector3 origin = TranslationOf(localMatrices[i]);
            const SpringVector3 rotatedOrigin =
                TransformPoint(origin, rotation);
            rotation.m[3][0] = origin.x - rotatedOrigin.x;
            rotation.m[3][1] = origin.y - rotatedOrigin.y;
            rotation.m[3][2] = origin.z - rotatedOrigin.z;
            const MATRIX userLocalMatrix =
                MMult(localMatrices[i], rotation);
            MV1SetFrameUserLocalMatrix(modelHandle,
                                       chain.joints[i].frameIndex,
                                       userLocalMatrix);
            accumulated = Multiply(accumulated, worldRotation);
        }
    }
    resetRequested_ = false;
}
