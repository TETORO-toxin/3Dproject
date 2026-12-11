/// @file PlayerCombat.cpp
/// @brief コイン投げ、スローモーション中の反射候補選択、ジャスト判定。

#include "Player.h"

#include <algorithm>
#include <cmath>

#include "../Sys/Input.h"
#include "Enemy.h"
#include "GameParameters.h"

namespace {

constexpr float kComboWindowSeconds = 4.0f;
constexpr float kReflectDrawSeconds = 0.8f;
constexpr float kJustFeedbackSeconds = 0.9f;

/// @brief 反射先の敵を選ぶ。
/// @details 保持中に表示するガイドと、離した瞬間の命中判定で同じ選択を
///          使うことで、「見えていた相手に当たる」ことを保証する。
///          カメラ前方にいる敵を優先し、ロックオン対象は範囲内なら最優先する。
Enemy* SelectReflectCandidate(const VECTOR& coinPosition,
                              const VECTOR& cameraForward,
                              const std::vector<std::unique_ptr<Enemy>>& enemies,
                              Enemy* preferredTarget,
                              VECTOR& candidatePosition)
{
    Enemy* bestEnemy = nullptr;
    float bestScore = 1.0e9f;
    const float range = GameParameters::kCoinReflectRange;

    for (const std::unique_ptr<Enemy>& enemy : enemies) {
        if (!enemy || enemy->IsDead()) {
            continue;
        }
        const VECTOR chestPosition = VAdd(enemy->GetPosition(), VGet(0.0f, 1.0f, 0.0f));
        const VECTOR difference = VSub(chestPosition, coinPosition);
        const float distanceSquared = VDot(difference, difference);
        if (distanceSquared > range * range) {
            continue;
        }
        const float distance = std::sqrt(distanceSquared);
        const float horizontalLength =
            std::sqrt(difference.x * difference.x + difference.z * difference.z);
        const float forwardDot =
            horizontalLength > 0.001f
                ? (difference.x * cameraForward.x + difference.z * cameraForward.z) /
                      horizontalLength
                : 1.0f;
        const bool isPreferred = enemy.get() == preferredTarget;
        // 横・後方の敵は選ばない。ロックオン対象だけは真後ろ以外を許容する。
        if (forwardDot < (isPreferred ? -0.35f : 0.42f)) {
            continue;
        }
        float score = (1.0f - forwardDot) * 2.2f + (distance / range) * 0.8f;
        if (isPreferred) {
            score -= 10.0f;
        }
        if (score < bestScore) {
            bestScore = score;
            bestEnemy = enemy.get();
            candidatePosition = chestPosition;
        }
    }
    return bestEnemy;
}

} // namespace

bool Player::IsJustWindow() const
{
    return IsThrowCharging() && isCoinAlive_ &&
           std::abs(coinVelocity_.y) <=
               GameParameters::kJustCoinVerticalSpeedThreshold;
}

void Player::CancelCoinThrow()
{
    state_ = PlayerState::Normal;
    isCoinAlive_ = false;
    reflectCandidate_ = nullptr;
}

void Player::UpdateCoinThrow(float rawDeltaTime,
                             const InputState& input,
                             const std::vector<std::unique_ptr<Enemy>>& enemies,
                             Enemy* preferredTarget)
{
    if (reflectDrawTimer_ > 0.0f) {
        reflectDrawTimer_ -= rawDeltaTime;
        if (reflectDrawTimer_ <= 0.0f) {
            reflectDrawTimer_ = 0.0f;
            isReflectShotVisible_ = false;
        }
    }
    justFeedbackTimer_ = std::max(0.0f, justFeedbackTimer_ - rawDeltaTime);
    if (comboTimer_ > 0.0f) {
        comboTimer_ -= rawDeltaTime;
        if (comboTimer_ <= 0.0f) {
            comboCount_ = 0;
        }
    }

    if (!IsThrowCharging()) {
        if (!input.isCoinAttackPressed || IsDead() || IsDodging()) {
            return;
        }
        state_ = PlayerState::ThrowCharging;
        isCoinAlive_ = true;
        reflectCandidate_ = nullptr;
        wasLastHitJust_ = false;

        const VECTOR forward = GetCameraForwardXZ();
        targetYaw_ = std::atan2(forward.x, forward.z);
        currentYaw_ = targetYaw_;

        // 肩越しカメラで隠れないよう、右肩の外側から投げる。
        const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
        coinPosition_ = VAdd(position_, VGet(0.0f, 1.55f, 0.0f));
        coinPosition_ = VAdd(coinPosition_, VScale(forward, 1.2f));
        coinPosition_ = VAdd(coinPosition_, VScale(right, 0.55f));
        coinVelocity_ = VGet(forward.x * GameParameters::kCoinForwardSpeed,
                             GameParameters::kCoinUpwardSpeed,
                             forward.z * GameParameters::kCoinForwardSpeed);
        isReflectShotVisible_ = false;
        didReflectHit_ = false;
        reflectTargetPosition_ = coinPosition_;
        reflectDrawTimer_ = 0.0f;
        PlayAnimation(PlayerAnimation::Aim, false, AnimationLayer::Upper);
        return;
    }

    // コインだけは専用倍率で進める。世界側の倍率と二重に掛けない。
    const float coinDeltaTime = rawDeltaTime * GameParameters::kCoinTimescale;
    coinVelocity_.y -= GameParameters::kCoinGravity * coinDeltaTime;
    coinPosition_ = VAdd(coinPosition_, VScale(coinVelocity_, coinDeltaTime));
    reflectCandidate_ = SelectReflectCandidate(
        coinPosition_, GetCameraForwardXZ(), enemies, preferredTarget,
        reflectCandidatePosition_);

    if (coinPosition_.y <= 0.0f) {
        // 地面に落ちたら反射は不成立。コンボも途切れる。
        coinPosition_.y = 0.0f;
        CancelCoinThrow();
        isReflectShotVisible_ = false;
        comboCount_ = 0;
        comboTimer_ = 0.0f;
        return;
    }

    if (input.isCoinAttackHeld) {
        return;
    }

    // 入力を離した瞬間に、ガイドが示していた候補へ反射させる。
    const bool isJust = IsJustWindow();
    Enemy* targetEnemy =
        reflectCandidate_ != nullptr && !reflectCandidate_->IsDead()
            ? reflectCandidate_
            : nullptr;
    wasLastHitJust_ = false;

    if (targetEnemy != nullptr) {
        const bool wasAirborne = targetEnemy->IsAirborne();
        float damage = GameParameters::kDamagePerCoin;
        if (isJust) {
            damage *= GameParameters::kJustDamageMultiplier;
        }
        if (wasAirborne) {
            damage *= GameParameters::kAirborneDamageMultiplier;
        }
        const float weakGain = isJust ? GameParameters::kWeakGainPerJustCoin
                                      : GameParameters::kWeakGainPerCoin;

        didReflectHit_ = true;
        reflectTargetPosition_ = reflectCandidatePosition_;
        const bool wasKilled = targetEnemy->ApplyReflectHit(damage, weakGain);
        if (!wasKilled && wasAirborne) {
            targetEnemy->FinishAirborneAssault();
        }

        ++comboCount_;
        maxComboCount_ = std::max(maxComboCount_, comboCount_);
        comboTimer_ = kComboWindowSeconds;
        if (isJust) {
            ++justCount_;
            wasLastHitJust_ = true;
            justFeedbackTimer_ = kJustFeedbackSeconds;
        }
    } else {
        didReflectHit_ = false;
        // 外れた弾道はカメラ前方へ伸ばし、狙った方向が分かるようにする。
        const VECTOR forward = GetCameraForwardXZ();
        reflectTargetPosition_ =
            VAdd(coinPosition_, VAdd(VScale(forward, 6.0f), VGet(0.0f, 0.5f, 0.0f)));
        comboCount_ = 0;
        comboTimer_ = 0.0f;
    }

    isReflectShotVisible_ = true;
    reflectDrawTimer_ = kReflectDrawSeconds;
    CancelCoinThrow();
}
