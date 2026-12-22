/// @file PlayerMovement.cpp
/// @brief プレイヤーの移動・ジャンプ・ダッシュと被弾処理。

#include "Player.h"

#include <algorithm>
#include <cmath>

#include "../Sys/AudioManager.h"
#include "../Sys/EffectManager.h"
#include "../Sys/TuningConfig.h"
#include "../Sys/Input.h"
#include "Arena.h"
#include "CameraRig.h"

namespace {

/// @brief 地上での加速・減速。短く反応し、入力を離すとすぐ止まる。
constexpr float kGroundAcceleration = 72.0f;
constexpr float kGroundDeceleration = 96.0f;
/// @brief 空中での加速・減速。地上より弱く、跳んだ勢いを残す。
constexpr float kAirAcceleration = 30.0f;
constexpr float kAirDeceleration = 10.0f;
constexpr float kHurtInvulnerableSeconds = 1.0f;
/// @brief 上昇時と落下時で重力を変え、滞空感を抑えて着地を速くする。
constexpr float kRisingGravity = -30.0f;
constexpr float kFallingGravity = -42.0f;
/// @brief ジャンプ入力を離したとき、上昇速度へ掛ける倍率。
constexpr float kJumpCutMultiplier = 0.45f;
constexpr float kCoyoteSeconds = 0.10f;
constexpr float kJumpBufferSeconds = 0.12f;
constexpr float kYawTurnSpeed = 14.0f;

/// @brief XZ平面で正規化する。長さが無い場合は代替方向を返す。
VECTOR NormalizeXZ(const VECTOR& vector, const VECTOR& fallback)
{
    const float length = std::sqrt(vector.x * vector.x + vector.z * vector.z);
    if (length < 0.000001f) {
        return fallback;
    }
    return VGet(vector.x / length, 0.0f, vector.z / length);
}

/// @brief 水平速度を目標速度へ、加速度の上限内で近づける。
VECTOR ApproachHorizontalVelocity(const VECTOR& current,
                                  const VECTOR& target,
                                  float maxDelta)
{
    const VECTOR difference = VSub(target, current);
    const float distance = std::sqrt(difference.x * difference.x +
                                     difference.z * difference.z);
    if (distance <= maxDelta || distance < 0.000001f) {
        return target;
    }
    return VAdd(current, VScale(difference, maxDelta / distance));
}

} // namespace

VECTOR Player::GetCameraForwardXZ() const
{
    if (camera_ != nullptr) {
        return NormalizeXZ(camera_->GetForwardXZ(), VGet(0.0f, 0.0f, 1.0f));
    }
    return VGet(std::sin(currentYaw_), 0.0f, std::cos(currentYaw_));
}

void Player::ResetForBattle()
{
    springBones_.RequestReset();
    position_ = VGet(0.0f, 0.0f, -16.0f); // 南搬入口から中央基壇を望む開始位置
    horizontalVelocity_ = VGet(0.0f, 0.0f, 0.0f);
    verticalVelocity_ = 0.0f;
    isOnGround_ = true;
    coyoteTimer_ = 0.0f;
    jumpBufferTimer_ = 0.0f;
    currentYaw_ = 0.0f;
    targetYaw_ = 0.0f;
    maxHitPoints_ = tuningConfig_->GetValues().player.maxHitPoints;
    hitPoints_ = maxHitPoints_;
    isDashing_ = false;
    dashBlend_ = 0.0f;
    hurtInvulnerableTimer_ = 0.0f;

    ClearCoins();
    availableCoinCount_ = 5;
    coinThrowCooldownTimer_ = 0.0f;
    shootCooldownTimer_ = 0.0f;
    shootBufferTimer_ = 0.0f;
    isAimHeld_ = false;
    wasAimHeld_ = false;
    aimBlend_ = 0.0f;
    isAimDirectionFrozen_ = false;
    reticleSpreadDegrees_ =
        tuningConfig_->GetValues().gun.hipSpreadDegrees;
    reticleTarget_ = ReticleTarget::None;
    magazineAmmo_ = GetMagazineCapacity();
    reloadTimer_ = 0.0f;
    reloadDurationSeconds_ = tuningConfig_->GetValues().gun.reloadSeconds;
    shootActionTimer_ = 0.0f;
    coinThrowActionTimer_ = 0.0f;
    muzzleFlashTimer_ = 0.0f;
    hitStopTimer_ = 0.0f;
    justFeedbackTimer_ = 0.0f;
    for (Tracer& tracer : tracers_) {
        tracer.timer = 0.0f;
    }
    for (Particle& particle : particles_) {
        particle.timer = 0.0f;
    }
    for (ShockwaveRing& ring : shockwaves_) {
        ring.timer = 0.0f;
    }
    ambientDustTimer_ = 0.0f;
    for (DamageNumber& number : damageNumbers_) {
        number.timer = 0.0f;
    }
    comboCount_ = 0;
    maxComboCount_ = 0;
    justCount_ = 0;
    comboTimer_ = 0.0f;
    killChainCount_ = 0;
    killChainTimer_ = 0.0f;
    killChainBonusScore_ = 0;
    coinKillBonusScore_ = 0;
    lastCoinKillBonusScore_ = 0;
    coinKillFeedbackTimer_ = 0.0f;
    stylePoints_ = 0.0f;
    maxStylePoints_ = 0.0f;
    styleDecayTimer_ = 0.0f;

    ClearUpperAnimation();
    rootMotionTracker_.Reset();
    rootMotionCorrection_ = VGet(0.0f, 0.0f, 0.0f);
    isRootMotionEnabled_ = false;
    animator_.Reset(AnimatorState::Idle);
    previousAnimatorState_ = AnimatorState::Idle;
    lastAnimatorParameters_ = AnimatorParameters{};
    PlayAnimation(PlayerAnimation::Idle, true, AnimationLayer::Lower);
}

bool Player::TakeDamage(float damage)
{
    if (damage <= 0.0f || IsDead() || IsInvulnerable()) {
        return false;
    }
    hitPoints_ = std::max(0.0f, hitPoints_ - damage);
    hurtInvulnerableTimer_ = kHurtInvulnerableSeconds;
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::PlayerHurt);
        audioManager_->PlayVoice(VoiceLine::Hurt);
    }
    if (effectManager_ != nullptr) {
        effectManager_->Play(EffectEvent::PlayerHurt,
                             VAdd(position_, VGet(0.0f, 1.2f, 0.0f)),
                             currentYaw_);
    }
    // 被弾でコンボとスタイルを落とす。空中のコインはそのまま使える。
    comboCount_ = 0;
    comboTimer_ = 0.0f;
    killChainCount_ = 0;
    killChainTimer_ = 0.0f;
    stylePoints_ *= 0.5f;
    styleDecayTimer_ = 0.0f;
    return true;
}

void Player::PreviewPlayAnimation(int animationIndex)
{
    if (animationIndex < 0 ||
        animationIndex >= static_cast<int>(PlayerAnimation::Count)) {
        return;
    }
    const PlayerAnimation animation =
        static_cast<PlayerAnimation>(animationIndex);
    const bool isLooping = animation == PlayerAnimation::Idle ||
                           animation == PlayerAnimation::Move ||
                           animation == PlayerAnimation::Aim ||
                           animation == PlayerAnimation::Dash;
    // タイトル・調整プレビューでもアニメーターの表示と食い違わないよう合わせる。
    animator_.Reset(static_cast<AnimatorState>(animationIndex));
    PlayAnimation(ResolvePlayableAnimation(animation), isLooping,
                  AnimationLayer::Full);
}

void Player::UpdatePreviewAnimation(float deltaTime)
{
    UpdateAnimation(deltaTime);
}

void Player::UpdateLogic(float deltaTime, const InputState& input)
{
    const PlayerTuning& tuning = tuningConfig_->GetValues().player;
    hurtInvulnerableTimer_ = std::max(0.0f, hurtInvulnerableTimer_ - deltaTime);

    const VECTOR cameraForward = GetCameraForwardXZ();
    const VECTOR cameraRight = VGet(cameraForward.z, 0.0f, -cameraForward.x);
    // 入力規約では前進が moveY の負方向（Wキー／スティック上）である。
    VECTOR desiredMove = VAdd(VScale(cameraRight, input.moveX),
                              VScale(cameraForward, -input.moveY));
    const float desiredLength =
        std::sqrt(desiredMove.x * desiredMove.x + desiredMove.z * desiredMove.z);
    if (desiredLength > 1.0f) {
        desiredMove = VScale(desiredMove, 1.0f / desiredLength);
    }
    const bool isMoving = desiredLength > 0.0001f;
    isAimHeld_ = input.isAimHeld && !IsDead() && !isAimDirectionFrozen_;
    if (isAimHeld_ && !wasAimHeld_) {
        // 構えた直後はレティクルが開いた状態から収束していく。
        reticleSpreadDegrees_ = std::max(
            reticleSpreadDegrees_,
            tuningConfig_->GetValues().gun.aimInitialSpreadDegrees);
        if (audioManager_ != nullptr) {
            audioManager_->Play(SoundEffect::Aim);
        }
        RequestAimAnimation();
    }
    wasAimHeld_ = isAimHeld_;
    {
        const float blendSeconds = std::max(
            0.01f, tuningConfig_->GetValues().camera.aimBlendSeconds);
        const float aimTarget = isAimHeld_ ? 1.0f : 0.0f;
        const float maxStep = deltaTime / blendSeconds;
        aimBlend_ = aimBlend_ < aimTarget
                        ? std::min(aimTarget, aimBlend_ + maxStep)
                        : std::max(aimTarget, aimBlend_ - maxStep);
    }
    bool jumpTrigger = false;

    // ダッシュは押している間だけ。構え・射撃・空中コイン照準中は
    // 照準を優先してダッシュしない。無敵は付かない。
    const bool wasDashing = isDashing_;
    isDashing_ = input.isDashHeld && isMoving && !IsDead() && !isAimHeld_ &&
                 !input.isShootHeld && !HasCoinInAir();
    if (isDashing_ && !wasDashing) {
        // ダッシュ開始でリロードをキャンセルできる。弾は戻らない。
        CancelReload();
        if (audioManager_ != nullptr) {
            audioManager_->Play(SoundEffect::Dodge);
        }
        if (effectManager_ != nullptr) {
            effectManager_->Play(EffectEvent::Dodge, position_, currentYaw_);
        }
    }
    {
        const float dashTarget = isDashing_ ? 1.0f : 0.0f;
        const float maxStep = deltaTime / 0.18f;
        dashBlend_ = dashBlend_ < dashTarget
                         ? std::min(dashTarget, dashBlend_ + maxStep)
                         : std::max(dashTarget, dashBlend_ - maxStep);
    }
    if (camera_ != nullptr) {
        camera_->SetDashRate(dashBlend_);
    }

    if (isRootMotionEnabled_ && !IsDead()) {
        // ルートモーション有効ステートではアニメーションの移動量が
        // 位置を動かすため、コード側の速度は止めて二重移動を防ぐ。
        // 向きは入力で変えられるため、進行方向の操舵はできる。
        horizontalVelocity_ = VGet(0.0f, 0.0f, 0.0f);
    } else {
        const float aimMoveSpeed =
            tuning.moveSpeed *
            tuningConfig_->GetValues().camera.aimMoveSpeedScale;
        const float moveSpeed =
            aimBlend_ > 0.05f
                ? aimMoveSpeed
                : (HasCoinInAir() || input.isShootHeld)
                      ? tuning.aimingMoveSpeed
                      : tuning.moveSpeed *
                            (1.0f + (std::clamp(tuning.dashSpeedScale, 1.0f,
                                                3.0f) -
                                     1.0f) *
                                        dashBlend_);
        const VECTOR targetVelocity =
            IsDead() ? VGet(0.0f, 0.0f, 0.0f)
                     : VScale(desiredMove, moveSpeed);
        const float acceleration = isOnGround_
            ? (isMoving ? kGroundAcceleration : kGroundDeceleration)
            : (isMoving ? kAirAcceleration : kAirDeceleration);
        horizontalVelocity_ = ApproachHorizontalVelocity(
            horizontalVelocity_, targetVelocity, acceleration * deltaTime);
    }
    position_.x += horizontalVelocity_.x * deltaTime;
    position_.z += horizontalVelocity_.z * deltaTime;
    // 柱・遮蔽物・境界壁へめり込まないよう押し戻す。
    const VECTOR beforeCollision = position_;
    Arena::ResolveCollision(position_, GetCapsuleRadius());
    if (position_.x != beforeCollision.x) {
        horizontalVelocity_.x = 0.0f;
    }
    if (position_.z != beforeCollision.z) {
        horizontalVelocity_.z = 0.0f;
    }
    if (isOnGround_) {
        // スロープと段差へ追従する。大きく下がる場所では落下へ移る。
        // 通路の下では地面高さが頭上にあるため、そのまま下を通る。
        const float groundHeight = Arena::SupportHeight(
            position_.x, position_.z, position_.y);
        if (groundHeight <= position_.y + 0.55f &&
            groundHeight >= position_.y - 0.9f) {
            position_.y = groundHeight;
        } else if (groundHeight < position_.y - 0.9f) {
            isOnGround_ = false;
            verticalVelocity_ = 0.0f;
        }
    }

    // WIPEOUT演出中は空中コインが残っていても照準方向へ向かない。
    // 演出カメラの切り替えにプレイヤーの向きが付いてこないようにする。
    const bool isAiming = !isAimDirectionFrozen_ &&
        (isAimHeld_ || HasCoinInAir() || input.isShootHeld);
    const VECTOR facingDirection =
        isAiming ? cameraForward : desiredMove;
    if (std::abs(facingDirection.x) > 0.0001f || std::abs(facingDirection.z) > 0.0001f) {
        targetYaw_ = std::atan2(facingDirection.x, facingDirection.z);
        float difference = targetYaw_ - currentYaw_;
        while (difference > DX_PI_F) {
            difference -= DX_PI_F * 2.0f;
        }
        while (difference < -DX_PI_F) {
            difference += DX_PI_F * 2.0f;
        }
        // 照準中はカメラ方向へ追従させるため、旋回を速くする。
        const float maxStep =
            kYawTurnSpeed * (isAiming ? 2.0f : 1.0f) * deltaTime;
        currentYaw_ = std::abs(difference) <= maxStep
                          ? targetYaw_
                          : currentYaw_ + (difference > 0.0f ? maxStep : -maxStep);
    }

    // 着地直前・離陸直後の入力を取りこぼさないよう、短い猶予を持たせる。
    coyoteTimer_ = isOnGround_ ? kCoyoteSeconds
                                : std::max(0.0f, coyoteTimer_ - deltaTime);
    jumpBufferTimer_ = input.isJumpPressed
                           ? kJumpBufferSeconds
                           : std::max(0.0f, jumpBufferTimer_ - deltaTime);
    if (jumpBufferTimer_ > 0.0f && coyoteTimer_ > 0.0f && !IsDead()) {
        verticalVelocity_ = tuning.jumpVelocity;
        isOnGround_ = false;
        coyoteTimer_ = 0.0f;
        jumpBufferTimer_ = 0.0f;
        if (audioManager_ != nullptr) {
            audioManager_->Play(SoundEffect::Jump);
        }
        if (effectManager_ != nullptr) {
            effectManager_->Play(EffectEvent::Jump, position_, currentYaw_);
        }
        jumpTrigger = true;
    }
    if (!input.isJumpHeld && verticalVelocity_ > 0.0f) {
        // ボタンを離したら上昇速度に上限を掛け、小ジャンプを使い分ける。
        verticalVelocity_ = std::min(
            verticalVelocity_, tuning.jumpVelocity * kJumpCutMultiplier);
    }

    if (!isOnGround_) {
        const float gravity = verticalVelocity_ > 0.0f ? kRisingGravity
                                                       : kFallingGravity;
        const float previousY = position_.y;
        verticalVelocity_ += gravity * deltaTime;
        position_.y += verticalVelocity_ * deltaTime;
        // 通路の下で跳んだ場合はデッキ上面へ吸い付かず、床へ着地する。
        const float landingHeight = Arena::SupportHeight(
            position_.x, position_.z, previousY);
        if (verticalVelocity_ <= 0.0f && position_.y <= landingHeight) {
            // 落下速度が十分なときだけ着地音を出し、小さな段差では鳴らさない。
            if (verticalVelocity_ < -3.0f) {
                if (audioManager_ != nullptr) {
                    audioManager_->Play(SoundEffect::Land);
                }
                if (effectManager_ != nullptr) {
                    effectManager_->Play(EffectEvent::Land, position_,
                                         currentYaw_);
                }
            }
            position_.y = landingHeight;
            verticalVelocity_ = 0.0f;
            isOnGround_ = true;
        }
    }

    // ステート選択はアニメーターへ任せる。着地したフレームでは
    // 接地として評価されるため、移動／待機へそのまま戻る。
    AnimatorParameters parameters;
    parameters.speed = std::sqrt(horizontalVelocity_.x * horizontalVelocity_.x +
                                 horizontalVelocity_.z * horizontalVelocity_.z);
    if (isRootMotionEnabled_ && deltaTime > 0.0f) {
        // ルートモーション中は実際の移動量から速度を求める。
        const VECTOR rootDelta = rootMotionTracker_.GetLastDelta();
        parameters.speed = std::sqrt(rootDelta.x * rootDelta.x +
                                     rootDelta.z * rootDelta.z) /
                           deltaTime;
    }
    parameters.moveInput = std::min(1.0f, desiredLength);
    parameters.isGrounded = isOnGround_;
    parameters.isAiming =
        !isAimDirectionFrozen_ && (isAimHeld_ || input.isShootHeld);
    parameters.isReloading = IsReloading();
    // 回避ステートは使わない。ダッシュ中は専用アニメーションへ遷移する。
    parameters.dodgeTrigger = false;
    parameters.isDodging = false;
    parameters.isDashing = isDashing_;
    parameters.jumpTrigger = jumpTrigger;
    UpdateAnimator(deltaTime, parameters);
    UpdateAnimation(deltaTime);
}
