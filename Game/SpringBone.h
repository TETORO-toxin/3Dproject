/// @file SpringBone.h
/// @brief VRoid（VRM）の揺れもの（SpringBone）物理とモデルへの反映。

#pragma once

#include <cmath>
#include <string>
#include <vector>

#include "DxLib.h"

struct SpringBonesTuning;

/// @brief 揺れもの物理で使う3次元ベクトル。DxLibに依存しない計算用。
struct SpringVector3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    SpringVector3 operator+(const SpringVector3& other) const
    {
        return {x + other.x, y + other.y, z + other.z};
    }
    SpringVector3 operator-(const SpringVector3& other) const
    {
        return {x - other.x, y - other.y, z - other.z};
    }
    SpringVector3 operator*(float scale) const
    {
        return {x * scale, y * scale, z * scale};
    }
};

inline float SpringLength(const SpringVector3& value)
{
    return std::sqrt(value.x * value.x + value.y * value.y +
                     value.z * value.z);
}

inline SpringVector3 SpringNormalize(const SpringVector3& value,
                                     const SpringVector3& fallback)
{
    const float length = SpringLength(value);
    if (length <= 0.000001f) {
        return fallback;
    }
    return value * (1.0f / length);
}

/// @brief 揺れもの1関節分の物理パラメータ。
struct SpringJointParameters {
    float stiffness = 1.0f;    ///< 元の位置へ戻る硬さ。
    float dragPower = 0.4f;    ///< 減衰。大きいほどすぐ止まる。
    float gravityPower = 1.0f; ///< 重力の強さ。
    SpringVector3 gravityDirection{0.0f, -1.0f, 0.0f};
    float hitRadius = 0.02f;   ///< 衝突判定の半径（ワールド単位）。
    float angleLimitRadians = 1.2f; ///< 元の向きからの最大角度。
    float motionSmoothness = 0.35f; ///< 速度の急な変化を均す割合。
};

/// @brief 衝突球1つ分。
struct SpringColliderSphere {
    SpringVector3 center;
    float radius = 0.1f;
};

/// @brief 揺れもの1関節分のVerlet積分。
/// @details 関節の先端点（テール）をワールド座標でシミュレーションする。
///          毎フレームの確保を避けるため、状態は固定メンバだけを持つ。
struct SpringJointSimulation {
    SpringVector3 current;  ///< 現在のテール位置。
    SpringVector3 previous; ///< 前ステップのテール位置。
    float restLength = 0.1f; ///< 関節からテールまでの長さ。
    SpringVector3 smoothedVelocity; ///< 均した前ステップ速度。
    bool isInitialized = false;

    void Reset(const SpringVector3& tailPosition)
    {
        current = tailPosition;
        previous = tailPosition;
        smoothedVelocity = SpringVector3{};
        isInitialized = true;
    }

    /// @brief 1ステップ進める。
    /// @param jointPosition 関節（根元）のワールド位置。
    /// @param restTailPosition アニメーションどおりのテール位置。
    /// @param parameters 物理パラメータ。
    /// @param colliders 衝突球の配列。
    /// @param colliderCount 衝突球の数。
    /// @param deltaTime 固定ステップの経過秒。
    void Step(const SpringVector3& jointPosition,
              const SpringVector3& restTailPosition,
              const SpringJointParameters& parameters,
              const SpringColliderSphere* colliders,
              int colliderCount,
              float deltaTime)
    {
        if (!isInitialized) {
            Reset(restTailPosition);
            return;
        }
        const float drag = std::fmin(0.95f, std::fmax(0.0f, parameters.dragPower));
        // 速度を前ステップと混ぜ、髪や服の揺れがカクつかないようにする。
        const float smoothness = std::fmin(
            0.9f, std::fmax(0.0f, parameters.motionSmoothness));
        const SpringVector3 rawVelocity =
            (current - previous) * (1.0f - drag);
        smoothedVelocity = smoothedVelocity * smoothness +
                           rawVelocity * (1.0f - smoothness);
        const SpringVector3 velocity = smoothedVelocity;
        previous = current;
        // 硬さは元の位置へのバネ、重力は一定加速度として加える。
        const SpringVector3 springForce =
            (restTailPosition - current) * (parameters.stiffness * 90.0f);
        const SpringVector3 gravity =
            SpringNormalize(parameters.gravityDirection,
                            SpringVector3{0.0f, -1.0f, 0.0f}) *
            (parameters.gravityPower * 9.8f);
        current = current + velocity +
                  (springForce + gravity) * (deltaTime * deltaTime);
        // 長さを保つ（距離拘束）。
        SpringVector3 offset = current - jointPosition;
        float length = SpringLength(offset);
        if (length <= 0.000001f) {
            offset = restTailPosition - jointPosition;
            length = SpringLength(offset);
            if (length <= 0.000001f) {
                current = restTailPosition;
                return;
            }
        }
        current = jointPosition + offset * (restLength / length);
        // 角度制限。元の向きから開きすぎないようにする。
        const SpringVector3 restDirection = SpringNormalize(
            restTailPosition - jointPosition, SpringVector3{0.0f, -1.0f, 0.0f});
        SpringVector3 direction = SpringNormalize(
            current - jointPosition, restDirection);
        const float cosine = direction.x * restDirection.x +
                             direction.y * restDirection.y +
                             direction.z * restDirection.z;
        const float limitCosine = std::cos(parameters.angleLimitRadians);
        if (cosine < limitCosine) {
            const SpringVector3 perpendicular =
                direction - restDirection * cosine;
            const float perpendicularLength = SpringLength(perpendicular);
            if (perpendicularLength > 0.000001f) {
                const float sine = std::sin(parameters.angleLimitRadians);
                direction = restDirection * limitCosine +
                            perpendicular * (sine / perpendicularLength);
                current = jointPosition + direction * restLength;
            }
        }
        // 衝突球へめり込まないよう押し出す。長さ拘束と交互に数回
        // 解き、最後は衝突を優先してめり込みを残さない。
        for (int iteration = 0; iteration < 3; ++iteration) {
            bool pushed = false;
            for (int i = 0; i < colliderCount; ++i) {
                const SpringVector3 difference =
                    current - colliders[i].center;
                const float minimum =
                    colliders[i].radius + parameters.hitRadius;
                const float distanceSquared = difference.x * difference.x +
                                              difference.y * difference.y +
                                              difference.z * difference.z;
                if (distanceSquared < minimum * minimum) {
                    const SpringVector3 normal = SpringNormalize(
                        difference, SpringVector3{0.0f, 1.0f, 0.0f});
                    current = colliders[i].center + normal * minimum;
                    pushed = true;
                }
            }
            if (!pushed || iteration == 2) {
                break;
            }
            const SpringVector3 constrained = current - jointPosition;
            const float constrainedLength = SpringLength(constrained);
            if (constrainedLength > 0.000001f) {
                current = jointPosition +
                          constrained * (restLength / constrainedLength);
            }
        }
    }
};

/// @brief モデル1体分の揺れもの。フレーム名でチェーンを解決する。
/// @details 設定が無い、ボーン名が見つからないチェーンは無効化され、
///          従来どおりアニメーションだけで動く。更新は固定ステップで、
///          チェーン数・ボーン数・衝突球数に上限を設ける。
class SpringBoneSystem {
public:
    /// @brief 設定とモデルからチェーンを構築する。
    void Initialize(int modelHandle, const SpringBonesTuning& tuning);

    /// @brief アニメーション適用後に揺れを重ねる。
    /// @param modelHandle 対象モデル。
    /// @param tuning 現在の設定（数値変更と構成変更を検知する）。
    /// @param deltaTime 経過秒。
    /// @param modelPosition モデルの描画位置。
    /// @param modelYawRadians モデルのヨー角。
    /// @param modelScale モデルの倍率。
    /// @param distanceToCamera カメラまでの距離。遠いと更新を間引く。
    /// @param modelPitchRadians 横倒し補正のピッチ（ヨーより先に回す）。
    /// @param modelRollRadians 横倒し補正のロール（ヨーより先に回す）。
    void Update(int modelHandle,
                const SpringBonesTuning& tuning,
                float deltaTime,
                const VECTOR& modelPosition,
                float modelYawRadians,
                float modelScale,
                float distanceToCamera,
                float modelPitchRadians = 0.0f,
                float modelRollRadians = 0.0f);

    /// @brief 次回更新で初期位置へ戻す（再開・ワープ時）。
    void RequestReset() { resetRequested_ = true; }

    /// @brief 有効なチェーン数。検証とデバッグ表示用。
    int GetActiveChainCount() const
    {
        return static_cast<int>(chains_.size());
    }

private:
    struct Joint {
        int frameIndex = -1;
        SpringJointSimulation simulation;
    };
    struct Collider {
        int frameIndex = -1;
        SpringVector3 offset; ///< モデル単位のオフセット。
        float radius = 0.1f;  ///< モデル単位の半径。
    };
    struct Chain {
        std::vector<Joint> joints;
        std::vector<Collider> colliders;
        SpringJointParameters parameters;
    };

    std::vector<Chain> chains_;
    unsigned long long signature_ = 0;
    float accumulator_ = 0.0f;
    float updateTimer_ = 0.0f;
    bool resetRequested_ = true;
    SpringVector3 lastRootPosition_;
    bool hasLastRootPosition_ = false;
};
