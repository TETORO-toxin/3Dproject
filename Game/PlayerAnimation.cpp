/// @file PlayerAnimation.cpp
/// @brief 下半身・上半身レイヤーのアニメーション再生とブレンド。

#include "Player.h"

#include <algorithm>
#include <cmath>

#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"
#include "Arena.h"
#include "CameraRig.h"

namespace {

/// @brief アニメーターのステートをプレイヤーのアニメーション種別へ写す。
PlayerAnimation ToPlayerAnimation(AnimatorState state)
{
    switch (state) {
    case AnimatorState::Move:
        return PlayerAnimation::Move;
    case AnimatorState::Jump:
        return PlayerAnimation::Jump;
    case AnimatorState::Dodge:
        return PlayerAnimation::Dodge;
    case AnimatorState::Aim:
    case AnimatorState::Attack:
        return PlayerAnimation::Aim;
    case AnimatorState::Shoot:
        return PlayerAnimation::Shoot;
    case AnimatorState::CoinThrow:
        return PlayerAnimation::CoinThrow;
    case AnimatorState::Reload:
        return PlayerAnimation::Reload;
    case AnimatorState::Dash:
        return PlayerAnimation::Dash;
    case AnimatorState::Idle:
    case AnimatorState::Count:
    default:
        return PlayerAnimation::Idle;
    }
}

/// @brief 再生時刻をループ／停止の規則に合わせて進める。
/// @brief ブレンド進行へ緩急を付ける。入りと抜けのポップを抑える。
float EaseBlendRate(float rate)
{
    const float t = std::clamp(rate, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float AdvanceAnimationTime(float timeSeconds,
                           float deltaTime,
                           float durationSeconds,
                           bool isLooping)
{
    const float advanced = timeSeconds + deltaTime;
    if (durationSeconds <= 0.0f) {
        return advanced;
    }
    return isLooping ? std::fmod(advanced, durationSeconds)
                     : std::min(advanced, durationSeconds);
}

} // namespace

void Player::PlayAnimation(PlayerAnimation animation, bool isLooping,
                           AnimationLayer layer, float blendSeconds,
                           float playbackSpeed)
{
    if (layer == AnimationLayer::Upper) {
        AttachAnimation(upperAnimation_, animation, isLooping, true,
                        blendSeconds, playbackSpeed);
        return;
    }
    if (layer == AnimationLayer::Full) {
        // 全身モーション中は上半身の構えを残さない。
        ClearUpperAnimation();
    }
    AttachAnimation(lowerAnimation_, animation, isLooping, false,
                    blendSeconds, playbackSpeed);
}

PlayerAnimation Player::ResolvePlayableAnimation(
    PlayerAnimation animation) const
{
    // ダッシュ専用アニメーションが未設定・ボーン不一致の場合は、
    // 移動アニメーションで代用し、従来の見た目を保つ。
    if (animation == PlayerAnimation::Dash) {
        const AnimationClip& clip =
            animationClips_[static_cast<size_t>(PlayerAnimation::Dash)];
        if (clip.modelHandle == -1 || !clip.boneMatch.isUsable) {
            return PlayerAnimation::Move;
        }
    }
    return animation;
}

float Player::LocomotionPlaybackScale(AnimatorState state,
                                      float speed) const
{
    // 実速度へ再生速度を寄せ、足滑りを抑える。ダッシュは
    // ダッシュ速度を基準にし、入り際の加速でも破綻しない幅にする。
    const PlayerTuning& player = tuningConfig_->GetValues().player;
    float referenceSpeed = std::max(1.0f, player.moveSpeed);
    if (state == AnimatorState::Dash) {
        referenceSpeed *= std::max(1.0f, player.dashSpeedScale);
    }
    return std::clamp(speed / referenceSpeed, 0.55f, 1.6f);
}

void Player::UpdateAnimator(float deltaTime,
                            const AnimatorParameters& parameters)
{
    lastAnimatorParameters_ = parameters;
    AnimatorParameters evaluated = parameters;
    evaluated.isUpperAimActive = upperAnimation_.hasCurrentAnimation;
    const AnimatorDecision decision = animator_.Update(
        deltaTime, evaluated, tuningConfig_->GetValues().animator.player);
    previousAnimatorState_ = decision.previousState;
    // ルートモーション設定は保存で実行中へ反映されるよう毎回取り込む。
    isRootMotionEnabled_ = decision.isRootMotionEnabled;
    isRootMotionVertical_ = decision.isRootMotionVertical;
    rootMotionScale_ = decision.rootMotionScale;
    if (decision.isStateChanged) {
        const bool isFullBody = decision.state == AnimatorState::Jump ||
                                decision.state == AnimatorState::Dodge;
        float playbackSpeed = decision.playbackSpeed;
        if (decision.state == AnimatorState::Move ||
            decision.state == AnimatorState::Dash) {
            playbackSpeed *= LocomotionPlaybackScale(decision.state,
                                                     parameters.speed);
        }
        PlayAnimation(
            ResolvePlayableAnimation(ToPlayerAnimation(decision.state)),
            decision.isLooping,
            isFullBody ? AnimationLayer::Full : AnimationLayer::Lower,
            decision.blendSeconds, playbackSpeed);
    } else {
        // 設定変更を実行中へ反映するため、再生設定だけ更新する。
        lowerAnimation_.blendDurationSeconds = decision.blendSeconds;
        lowerAnimation_.playbackSpeed = decision.playbackSpeed;
        if (decision.state == AnimatorState::Move ||
            decision.state == AnimatorState::Dash) {
            lowerAnimation_.playbackSpeed *=
                LocomotionPlaybackScale(decision.state, parameters.speed);
        }
        lowerAnimation_.isCurrentLooping = decision.isLooping;
    }
    if (decision.isUpperRestart) {
        PlayerAnimation upperAnimation =
            ToPlayerAnimation(decision.upperState);
        const AnimationClip& clip =
            animationClips_[static_cast<size_t>(upperAnimation)];
        if (clip.modelHandle == -1 || !clip.boneMatch.isUsable) {
            // 専用アニメーションが無い場合は構えを土台にし、
            // 銃の傾きや反動などの手続き的な動きで表現する。
            upperAnimation = PlayerAnimation::Aim;
        }
        PlayAnimation(upperAnimation, decision.isUpperLooping,
                      AnimationLayer::Upper, decision.upperBlendSeconds,
                      decision.upperPlaybackSpeed);
    }
}

void Player::RequestUpperAction(AnimatorState state)
{
    AnimatorParameters parameters = lastAnimatorParameters_;
    parameters.isAiming = isAimHeld_;
    parameters.isReloading = IsReloading();
    parameters.isUpperAimActive = upperAnimation_.hasCurrentAnimation;
    parameters.shootTrigger = state == AnimatorState::Shoot;
    parameters.coinThrowTrigger = state == AnimatorState::CoinThrow;
    parameters.reloadTrigger = state == AnimatorState::Reload;
    parameters.aimTrigger = state == AnimatorState::Aim;
    const AnimatorDecision decision = animator_.EvaluateAim(
        parameters, tuningConfig_->GetValues().animator.player);
    if (!decision.isUpperRestart) {
        return;
    }
    PlayerAnimation upperAnimation = ToPlayerAnimation(decision.upperState);
    const AnimationClip& clip =
        animationClips_[static_cast<size_t>(upperAnimation)];
    if (clip.modelHandle == -1 || !clip.boneMatch.isUsable) {
        upperAnimation = PlayerAnimation::Aim;
    }
    PlayAnimation(upperAnimation, decision.isUpperLooping,
                  AnimationLayer::Upper, decision.upperBlendSeconds,
                  decision.upperPlaybackSpeed);
}

void Player::SetAnimationBlendPreview(AnimatorState fromState,
                                      AnimatorState toState, float blendRate)
{
    const PlayerAnimation fromAnimation =
        ResolvePlayableAnimation(ToPlayerAnimation(fromState));
    const PlayerAnimation toAnimation =
        ResolvePlayableAnimation(ToPlayerAnimation(toState));
    if (lowerAnimation_.currentAnimation != toAnimation ||
        lowerAnimation_.previousAnimation != fromAnimation ||
        !lowerAnimation_.hasPreviousAnimation) {
        // 遷移元を先に付けてから遷移先を重ね、2つを残す。
        PlayAnimation(fromAnimation, true, AnimationLayer::Full, 0.0f);
        PlayAnimation(toAnimation, true, AnimationLayer::Lower, 1.0f);
    }
    lowerAnimation_.isBlendRateManual = true;
    lowerAnimation_.blendRate = std::clamp(blendRate, 0.0f, 1.0f);
    previousAnimatorState_ = fromState;
}

void Player::ClearAnimationBlendPreview()
{
    lowerAnimation_.isBlendRateManual = false;
    lowerAnimation_.blendRate = 1.0f;
}

void Player::RequestAimAnimation()
{
    RequestUpperAction(AnimatorState::Aim);
}

Player::AnimationPreviewInfo Player::GetAnimationPreviewInfo() const
{
    AnimationPreviewInfo info;
    info.stateName = AnimatorStateName(animator_.GetState());
    info.previousStateName = AnimatorStateName(previousAnimatorState_);
    info.stateTimeSeconds = animator_.GetStateTimeSeconds();
    const AnimationClip& clip =
        animationClips_[static_cast<size_t>(lowerAnimation_.currentAnimation)];
    info.clipTimeSeconds = lowerAnimation_.currentTimeSeconds;
    info.clipDurationSeconds = clip.durationSeconds;
    info.blendRate = lowerAnimation_.blendRate;
    info.speed = lastAnimatorParameters_.speed;
    info.moveInput = lastAnimatorParameters_.moveInput;
    info.isGrounded = lastAnimatorParameters_.isGrounded;
    info.isAiming = isAimHeld_ || lastAnimatorParameters_.isAiming;
    info.upperStateName =
        upperAnimation_.currentAnimation == PlayerAnimation::Shoot
            ? "Shoot"
        : upperAnimation_.currentAnimation == PlayerAnimation::CoinThrow
            ? "CoinThrow"
        : upperAnimation_.currentAnimation == PlayerAnimation::Reload
            ? "Reload"
            : "Aim";
    info.aimBlend = aimBlend_;
    info.reticleSpreadDegrees = reticleSpreadDegrees_;
    info.magazineAmmo = magazineAmmo_;
    info.magazineCapacity = GetMagazineCapacity();
    info.isReloading = IsReloading();
    info.isLooping = lowerAnimation_.isCurrentLooping;
    info.hasAnimation = lowerAnimation_.currentAttachIndex != -1;
    info.matchedBoneCount = clip.boneMatch.matchedCount;
    info.totalBoneCount = clip.boneMatch.totalCount;
    info.isBoneMatchUsable = clip.boneMatch.isUsable;
    info.isRootMotionEnabled = isRootMotionEnabled_;
    info.isRootMotionVertical = isRootMotionVertical_;
    info.rootMotionScale = rootMotionScale_;
    info.rootMotionDelta = rootMotionTracker_.GetLastDelta();
    info.rootMotionTotal = rootMotionTracker_.GetTotalDelta();
    return info;
}

void Player::AttachAnimation(AnimationLayerState& layerState,
                             PlayerAnimation animation,
                             bool isLooping,
                             bool isUpperLayer,
                             float blendSeconds,
                             float playbackSpeed)
{
    layerState.blendDurationSeconds = std::max(0.0f, blendSeconds);
    if (!isUpperLayer) {
        // 全身／下半身の切り替えではルート移動の基準を取り直し、
        // クリップ間の腰位置の差を移動として数えない。
        rootMotionTracker_.Reset();
    }
    const AnimationClip& clip = animationClips_[static_cast<size_t>(animation)];
    if (clip.modelHandle == -1 || baseModelHandle_ == -1 ||
        !clip.boneMatch.isUsable) {
        // ボーン名が合わないアニメーションはアタッチしない。付けると
        // ルートだけ動いてTポーズのまま浮いたり震えたりするため。
        // アニメーションが無い場合も状態だけ進め、描画側の
        // 上下動・前傾の代替表示に使う。
        if (layerState.currentAttachIndex != -1 &&
            baseModelHandle_ != -1) {
            MV1DetachAnim(baseModelHandle_,
                          layerState.currentAttachIndex);
        }
        layerState.currentAnimation = animation;
        layerState.hasCurrentAnimation = true;
        layerState.currentAttachIndex = -1;
        layerState.currentTotalTime = 0.0f;
        layerState.currentTimeSeconds = 0.0f;
        layerState.isCurrentLooping = isLooping;
        layerState.playbackSpeed = playbackSpeed;
        layerState.blendRate = 1.0f;
        return;
    }

    // 直前のアニメーションはブレンド用に1つだけ残す。
    if (layerState.previousAttachIndex != -1) {
        MV1DetachAnim(baseModelHandle_, layerState.previousAttachIndex);
    }
    layerState.previousAnimation = layerState.currentAnimation;
    layerState.hasPreviousAnimation = layerState.hasCurrentAnimation;
    layerState.previousAttachIndex = layerState.currentAttachIndex;
    layerState.previousTotalTime = layerState.currentTotalTime;
    layerState.previousTimeSeconds = layerState.currentTimeSeconds;
    layerState.isPreviousLooping = layerState.isCurrentLooping;
    layerState.previousPlaybackSpeed = layerState.playbackSpeed;

    layerState.currentAnimation = animation;
    layerState.hasCurrentAnimation = true;
    layerState.isCurrentLooping = isLooping;
    layerState.playbackSpeed = playbackSpeed;
    layerState.currentTimeSeconds = 0.0f;
    layerState.currentAttachIndex =
        MV1AttachAnim(baseModelHandle_, 0, clip.modelHandle, FALSE);
    // アタッチ成否は種別ごとに1回だけ記録する。失敗しても
    // 静止ポーズ＋代替表示で続行し、落ちない。
    static bool loggedAttachResult[static_cast<size_t>(
        PlayerAnimation::Count)] = {};
    const size_t animationIndex = static_cast<size_t>(animation);
    if (!loggedAttachResult[animationIndex]) {
        loggedAttachResult[animationIndex] = true;
        DebugLog::Write(
            "Player: アニメーションアタッチ%s path=%s\n",
            layerState.currentAttachIndex != -1 ? "成功" : "失敗",
            clip.path.c_str());
    }
    layerState.currentTotalTime =
        layerState.currentAttachIndex != -1
            ? MV1GetAttachAnimTotalTime(baseModelHandle_, layerState.currentAttachIndex)
            : 0.0f;
    layerState.blendRate =
        layerState.previousAttachIndex == -1 ||
                layerState.blendDurationSeconds <= 0.0f
            ? 1.0f
            : 0.0f;
}

void Player::ClearUpperAnimation()
{
    if (baseModelHandle_ != -1) {
        if (upperAnimation_.currentAttachIndex != -1) {
            MV1DetachAnim(baseModelHandle_, upperAnimation_.currentAttachIndex);
        }
        if (upperAnimation_.previousAttachIndex != -1) {
            MV1DetachAnim(baseModelHandle_, upperAnimation_.previousAttachIndex);
        }
    }
    upperAnimation_ = AnimationLayerState{};
}

void Player::UpdateAnimation(float deltaTime)
{
    UpdateAnimationLayer(lowerAnimation_, deltaTime, false);
    UpdateAnimationLayer(upperAnimation_, deltaTime, true);
    // 腰の移動を正規化し、足が地面から離れないよう補正する。
    // アニメーションが無い場合は補正をゼロへ戻す。
    // ルートモーション有効時は、描画から差し引いた腰の移動量の
    // 差分を位置へ加算する（描画側と相殺し、二重に動かない）。
    {
        const PlayerTuning& playerTuning =
            tuningConfig_->GetValues().player;
        const AnimationClip& currentClip = animationClips_[static_cast<size_t>(
            lowerAnimation_.currentAnimation)];
        const float modelYaw =
            currentYaw_ + playerTuning.yawOffsetDegrees * DX_PI_F / 180.0f;
        const bool hasAnimation = lowerAnimation_.currentAttachIndex != -1;
        const VECTOR targetCorrection =
            hasAnimation
                ? CalculateRootMotionCorrection(
                      baseModelHandle_, currentClip.boneMatch,
                      playerTuning.scale, modelYaw, isRootMotionVertical_)
                : VGet(0.0f, 0.0f, 0.0f);
        rootMotionCorrection_ = SmoothRootMotionCorrection(
            rootMotionCorrection_, targetCorrection, deltaTime);
        const VECTOR rawDeviation =
            hasAnimation
                ? CalculateRootMotionRawDeviation(
                      baseModelHandle_, currentClip.boneMatch,
                      playerTuning.scale, modelYaw)
                : VGet(0.0f, 0.0f, 0.0f);
        const VECTOR rootDelta = rootMotionTracker_.Update(
            rawDeviation, lowerAnimation_.currentTimeSeconds,
            lowerAnimation_.isCurrentLooping, lowerAnimation_.blendRate,
            isRootMotionEnabled_ && hasAnimation, isRootMotionVertical_,
            rootMotionScale_);
        if (rootDelta.x != 0.0f || rootDelta.y != 0.0f ||
            rootDelta.z != 0.0f) {
            position_ = VAdd(position_, rootDelta);
            if (isOnGround_) {
                const float groundHeight = Arena::SupportHeight(
                    position_.x, position_.z, position_.y);
                if (groundHeight <= position_.y + 0.55f) {
                    position_.y = std::max(position_.y, groundHeight);
                }
            }
            if (position_.y < 0.0f) {
                position_.y = 0.0f;
            }
            // 柱・遮蔽物・境界壁へめり込まないよう押し戻す。
            Arena::ResolveCollision(position_, 0.42f);
        }
    }
    // アニメーション適用後に揺れものを重ねる。設定が無ければ何もしない。
    const PlayerTuning& tuning = tuningConfig_->GetValues().player;
    const VECTOR forward =
        VGet(std::sin(currentYaw_), 0.0f, std::cos(currentYaw_));
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    VECTOR drawPosition = position_;
    drawPosition = VAdd(drawPosition, VScale(right, tuning.offset.x));
    drawPosition.y += tuning.offset.y;
    drawPosition = VAdd(drawPosition, VScale(forward, tuning.offset.z));
    const float distanceToCamera =
        camera_ != nullptr
            ? VSize(VSub(camera_->GetPosition(), position_))
            : 0.0f;
    springBones_.Update(
        baseModelHandle_, tuning.springBones, deltaTime, drawPosition,
        currentYaw_ + tuning.yawOffsetDegrees * DX_PI_F / 180.0f,
        tuning.scale, distanceToCamera);
}

void Player::UpdateAnimationLayer(AnimationLayerState& layerState,
                                  float deltaTime,
                                  bool isUpperLayer)
{
    if (!layerState.hasCurrentAnimation) {
        return;
    }
    if (!layerState.isBlendRateManual) {
        layerState.blendRate =
            layerState.blendDurationSeconds <= 0.0f
                ? 1.0f
                : std::min(1.0f, layerState.blendRate +
                                     deltaTime /
                                         layerState.blendDurationSeconds);
    }

    const AnimationClip& clip =
        animationClips_[static_cast<size_t>(layerState.currentAnimation)];
    layerState.currentTimeSeconds = AdvanceAnimationTime(
        layerState.currentTimeSeconds,
        deltaTime * layerState.playbackSpeed, clip.durationSeconds,
        layerState.isCurrentLooping);
    if (layerState.currentAttachIndex != -1 && layerState.currentTotalTime > 0.0f) {
        // 見た目用に調整した再生時間を、モデル本来の総時間へ写像する。
        const float duration = clip.durationSeconds > 0.0f
                                   ? clip.durationSeconds
                                   : 1.0f;
        const float ratio = std::clamp(
            layerState.currentTimeSeconds / duration, 0.0f, 1.0f);
        MV1SetAttachAnimTime(baseModelHandle_, layerState.currentAttachIndex,
                             ratio * layerState.currentTotalTime);
        MV1SetAttachAnimBlendRate(baseModelHandle_, layerState.currentAttachIndex,
                                  EaseBlendRate(layerState.blendRate));
    }

    if (layerState.hasPreviousAnimation && layerState.previousAttachIndex != -1) {
        const AnimationClip& previousClip =
            animationClips_[static_cast<size_t>(layerState.previousAnimation)];
        layerState.previousTimeSeconds = AdvanceAnimationTime(
            layerState.previousTimeSeconds,
            deltaTime * layerState.previousPlaybackSpeed,
            previousClip.durationSeconds, layerState.isPreviousLooping);
        if (layerState.previousTotalTime > 0.0f) {
            const float previousDuration =
                previousClip.durationSeconds > 0.0f
                    ? previousClip.durationSeconds
                    : 1.0f;
            const float ratio = std::clamp(
                layerState.previousTimeSeconds / previousDuration, 0.0f, 1.0f);
            MV1SetAttachAnimTime(baseModelHandle_, layerState.previousAttachIndex,
                                 ratio * layerState.previousTotalTime);
            MV1SetAttachAnimBlendRate(
                baseModelHandle_, layerState.previousAttachIndex,
                1.0f - EaseBlendRate(layerState.blendRate));
        }
        if (layerState.blendRate >= 1.0f &&
            !layerState.isBlendRateManual) {
            MV1DetachAnim(baseModelHandle_, layerState.previousAttachIndex);
            layerState.previousAttachIndex = -1;
            layerState.hasPreviousAnimation = false;
        }
    }

    // 上半身の非ループ動作（構え）が終わったら、下半身だけの表示へ戻す。
    if (isUpperLayer && !layerState.isCurrentLooping &&
        layerState.currentTimeSeconds + 0.001f >= clip.durationSeconds) {
        ClearUpperAnimation();
    }
}
