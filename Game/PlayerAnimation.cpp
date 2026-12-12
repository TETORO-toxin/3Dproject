/// @file PlayerAnimation.cpp
/// @brief 下半身・上半身レイヤーのアニメーション再生とブレンド。

#include "Player.h"

#include <algorithm>
#include <cmath>

#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"
#include "CameraRig.h"

namespace {

/// @brief ブレンド率の変化速度（/秒）。60fpsで1フレーム0.12進む従来値と同等。
constexpr float kBlendSpeedPerSecond = 7.2f;

/// @brief 再生時刻をループ／停止の規則に合わせて進める。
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

void Player::PlayAnimation(PlayerAnimation animation, bool isLooping, AnimationLayer layer)
{
    if (layer == AnimationLayer::Upper) {
        AttachAnimation(upperAnimation_, animation, isLooping, true);
        return;
    }
    if (layer == AnimationLayer::Full) {
        // 全身モーション中は上半身の構えを残さない。
        ClearUpperAnimation();
    }
    AttachAnimation(lowerAnimation_, animation, isLooping, false);
}

void Player::AttachAnimation(AnimationLayerState& layerState,
                             PlayerAnimation animation,
                             bool isLooping,
                             bool /*isUpperLayer*/)
{
    const AnimationClip& clip = animationClips_[static_cast<size_t>(animation)];
    if (clip.modelHandle == -1 || baseModelHandle_ == -1) {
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

    layerState.currentAnimation = animation;
    layerState.hasCurrentAnimation = true;
    layerState.isCurrentLooping = isLooping;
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
    layerState.blendRate = layerState.previousAttachIndex == -1 ? 1.0f : 0.0f;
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
    layerState.blendRate =
        std::min(1.0f, layerState.blendRate + kBlendSpeedPerSecond * deltaTime);

    const AnimationClip& clip =
        animationClips_[static_cast<size_t>(layerState.currentAnimation)];
    layerState.currentTimeSeconds = AdvanceAnimationTime(
        layerState.currentTimeSeconds, deltaTime, clip.durationSeconds,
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
                                  layerState.blendRate);
    }

    if (layerState.hasPreviousAnimation && layerState.previousAttachIndex != -1) {
        const AnimationClip& previousClip =
            animationClips_[static_cast<size_t>(layerState.previousAnimation)];
        layerState.previousTimeSeconds = AdvanceAnimationTime(
            layerState.previousTimeSeconds, deltaTime, previousClip.durationSeconds,
            layerState.isPreviousLooping);
        if (layerState.previousTotalTime > 0.0f) {
            const float previousDuration =
                previousClip.durationSeconds > 0.0f
                    ? previousClip.durationSeconds
                    : 1.0f;
            const float ratio = std::clamp(
                layerState.previousTimeSeconds / previousDuration, 0.0f, 1.0f);
            MV1SetAttachAnimTime(baseModelHandle_, layerState.previousAttachIndex,
                                 ratio * layerState.previousTotalTime);
            MV1SetAttachAnimBlendRate(baseModelHandle_, layerState.previousAttachIndex,
                                      1.0f - layerState.blendRate);
        }
        if (layerState.blendRate >= 1.0f) {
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
