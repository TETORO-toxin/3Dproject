/// @file EnemyAnimation.cpp
/// @brief 敵アニメーションの読み込みと再生。

#include "Enemy.h"

#include <algorithm>
#include <cmath>

#include "../Sys/AssetManager.h"
#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"
#include "Arena.h"

#include <string>
#include <vector>

namespace {

/// @brief アニメーション種別ごとの候補ファイルと従来の再生速度。
struct AnimationSource {
    EnemyAnimation animation;
    const char* fallbackPath;
    const char* variantPath;
    float playbackSpeed;
};

constexpr AnimationSource kAnimationSources[] = {
    {EnemyAnimation::Idle, "assets/models/mirai_Idle.mv1",
     "assets/models/NX_Idle.mv1", 1.0f},
    // 移動アニメーションの総時間がフレーム単位で返るモデルに合わせ、
    // 再生速度を大きくして見た目の歩調をそろえている。
    {EnemyAnimation::Move, "assets/models/mirai_move.mv1",
     "assets/models/NX_move.mv1", 30.0f},
    {EnemyAnimation::Attack, "assets/models/mirai_attack.mv1",
     "assets/models/NX_Attack.mv1", 1.0f},
};

/// @brief 設定からアニメーション種別ごとのファイルと再生時間を選ぶ。
const AnimationTuning& AnimationTuningFor(const EnemyTuning& tuning,
                                          EnemyAnimation animation)
{
    switch (animation) {
    case EnemyAnimation::Move:
        return tuning.move;
    case EnemyAnimation::Attack:
        return tuning.attack;
    case EnemyAnimation::Idle:
    case EnemyAnimation::Count:
    default:
        return tuning.idle;
    }
}

/// @brief アニメーターのステートを敵のアニメーション種別へ写す。
EnemyAnimation ToEnemyAnimation(AnimatorState state)
{
    switch (state) {
    case AnimatorState::Move:
    case AnimatorState::Dash:
        return EnemyAnimation::Move;
    case AnimatorState::Attack:
    case AnimatorState::Aim:
        return EnemyAnimation::Attack;
    case AnimatorState::Idle:
    case AnimatorState::Jump:
    case AnimatorState::Dodge:
    case AnimatorState::Count:
    default:
        return EnemyAnimation::Idle;
    }
}

} // namespace

void Enemy::LoadAnimations(AssetManager& assetManager)
{
    const EnemyTuning& tuning = tuningConfig_->GetValues().enemy;
    for (const AnimationSource& source : kAnimationSources) {
        const AnimationTuning& animationTuning =
            AnimationTuningFor(tuning, source.animation);
        AnimationClip& clip = animationClips_[static_cast<size_t>(source.animation)];
        // パスが空欄の場合は「アニメーション無し」の明示指定。
        // 別モデルの代替アニメーションを勝手に付けない。
        clip.modelHandle = animationTuning.path.empty()
                               ? -1
                               : assetManager.LoadFirstAvailableModel(
                                     std::vector<std::string>{
                                         tuningConfig_->ResolveAssetPath(
                                             animationTuning.path),
                                         source.fallbackPath,
                                         source.variantPath});
        clip.playbackSpeed = source.playbackSpeed;
        clip.path = animationTuning.path;
        if (clip.modelHandle != -1 && modelHandle_ != -1) {
            clip.boneMatch =
                EvaluateAnimationBoneMatch(modelHandle_, clip.modelHandle);
            if (!animationTuning.path.empty()) {
                DebugLog::Write(
                    "Enemy: ボーン照合 path=%s bones=%d/%d usable=%s\n",
                    animationTuning.path.c_str(),
                    clip.boneMatch.matchedCount, clip.boneMatch.totalCount,
                    clip.boneMatch.isUsable ? "YES" : "NO");
                if (!clip.boneMatch.isUsable) {
                    DebugLog::Write(
                        "Enemy: ボーン名が合っていないため動きません "
                        "path=%s「Mixamoアニメーションを入れる」から"
                        "取り込んでください\n",
                        animationTuning.path.c_str());
                }
            }
        }
        if (!animationTuning.path.empty()) {
            DebugLog::Write(
                "Enemy: アニメーション読み込み%s path=%s\n",
                clip.modelHandle != -1 ? "成功" : "失敗",
                animationTuning.path.c_str());
        }
        // 再生時間が指定された場合は、モデル本来の総時間から速度へ換算する。
        // 0の場合は従来の再生速度をそのまま使う。
        if (animationTuning.durationSeconds > 0.0f &&
            clip.modelHandle != -1 && MV1GetAnimNum(clip.modelHandle) > 0) {
            const float totalTime = MV1GetAnimTotalTime(clip.modelHandle, 0);
            if (totalTime > 0.0f) {
                clip.playbackSpeed = totalTime / animationTuning.durationSeconds;
            }
        }
        // 各MV1のモーションは1つだけなので、アタッチ時は番号0を使う。
        // キャッシュ共有ハンドルの変換は変更せず、直接描画時にだけ設定する。
    }
}

void Enemy::PlayAnimation(EnemyAnimation animation, bool isLooping,
                          float blendSeconds, float playbackSpeedScale)
{
    const float previousSpeedScale = playbackSpeedScale_;
    blendDurationSeconds_ = std::max(0.0f, blendSeconds);
    playbackSpeedScale_ = playbackSpeedScale;
    if (animation == currentAnimation_ &&
        (attachedAnimationIndex_ != -1 || hasAttemptedCurrentAnimation_)) {
        // 同じアニメーションを毎フレーム付け直すと再生時刻が戻り、
        // 震えて見える。失敗時も付け直しを繰り返さない。
        isAnimationLooping_ = isLooping;
        return;
    }
    hasAttemptedCurrentAnimation_ = true;
    // クリップ切り替えではルート移動の基準を取り直す。
    rootMotionTracker_.Reset();

    // 直前のアニメーションはブレンド用に1つだけ残す。
    if (previousAttachedAnimationIndex_ != -1 && modelHandle_ != -1) {
        MV1DetachAnim(modelHandle_, previousAttachedAnimationIndex_);
    }
    previousAnimation_ = currentAnimation_;
    previousAttachedAnimationIndex_ = attachedAnimationIndex_;
    previousAttachedAnimationTotalTime_ = attachedAnimationTotalTime_;
    previousAnimationTime_ = animationTime_;
    isPreviousAnimationLooping_ = isAnimationLooping_;
    previousPlaybackSpeed_ =
        animationClips_[static_cast<size_t>(currentAnimation_)]
            .playbackSpeed *
        previousSpeedScale;
    attachedAnimationIndex_ = -1;

    directAnimationModelHandle_ = -1;
    currentAnimation_ = animation;
    animationTime_ = 0.0f;
    isAnimationLooping_ = isLooping;
    attachedAnimationTotalTime_ = 0.0f;
    blendRate_ = previousAttachedAnimationIndex_ == -1 ||
                         blendDurationSeconds_ <= 0.0f
                     ? 1.0f
                     : 0.0f;
    if (blendRate_ >= 1.0f && previousAttachedAnimationIndex_ != -1 &&
        modelHandle_ != -1) {
        MV1DetachAnim(modelHandle_, previousAttachedAnimationIndex_);
        previousAttachedAnimationIndex_ = -1;
    }

    const AnimationClip& clip = animationClips_[static_cast<size_t>(animation)];
    if (clip.modelHandle == -1 || modelHandle_ == -1 ||
        !clip.boneMatch.isUsable) {
        // ボーン名が合わない場合はアタッチせず静止ポーズで表示する。
        return;
    }

    attachedAnimationIndex_ =
        MV1AttachAnim(modelHandle_, 0, clip.modelHandle, TRUE);
    // 敵は複数いるため、アタッチ成否は種別ごとに1回だけ記録する。
    static bool loggedAttachResult[static_cast<size_t>(
        EnemyAnimation::Count)] = {};
    const size_t animationIndex = static_cast<size_t>(animation);
    if (!loggedAttachResult[animationIndex]) {
        loggedAttachResult[animationIndex] = true;
        DebugLog::Write(
            "Enemy: アニメーションアタッチ%s path=%s\n",
            attachedAnimationIndex_ != -1 ? "成功" : "失敗",
            clip.path.c_str());
    }
    if (attachedAnimationIndex_ == -1) {
        // 骨名が合わない場合は別モデルへ差し替えず、本体モデルの
        // 静止ポーズ＋上下動で表示する（VRM取込時など）。
        return;
    }
    attachedAnimationTotalTime_ =
        MV1GetAttachAnimTotalTime(modelHandle_, attachedAnimationIndex_);
    MV1SetAttachAnimTime(modelHandle_, attachedAnimationIndex_, 0.0f);
    MV1SetAttachAnimBlendRate(modelHandle_, attachedAnimationIndex_,
                              blendRate_);
}

void Enemy::UpdateAnimator(float deltaTime,
                           const AnimatorParameters& parameters)
{
    lastAnimatorParameters_ = parameters;
    const AnimatorDecision decision = animator_.Update(
        deltaTime, parameters, tuningConfig_->GetValues().animator.enemy);
    previousAnimatorState_ = decision.previousState;
    isRootMotionEnabled_ = decision.isRootMotionEnabled;
    isRootMotionVertical_ = decision.isRootMotionVertical;
    rootMotionScale_ = decision.rootMotionScale;
    if (decision.isStateChanged) {
        PlayAnimation(ToEnemyAnimation(decision.state), decision.isLooping,
                      decision.blendSeconds, decision.playbackSpeed);
    } else {
        // 設定変更を実行中へ反映するため、再生設定だけ更新する。
        blendDurationSeconds_ = decision.blendSeconds;
        playbackSpeedScale_ = decision.playbackSpeed;
        isAnimationLooping_ = decision.isLooping;
    }
}

void Enemy::UpdateAnimatorPreview(const AnimatorParameters& parameters,
                                  float deltaTime)
{
    // 移動入力の向きは呼び出し側が speed に速さ、moveInput に大きさを入れ、
    // 向きは targetPosition_ へ入れて渡す（プレビュー専用の約束）。
    if (parameters.moveInput > 0.0001f && deltaTime > 0.0f) {
        const VECTOR direction = VSub(targetPosition_, position_);
        const float length =
            std::sqrt(direction.x * direction.x + direction.z * direction.z);
        if (length > 0.0001f) {
            if (!isRootMotionEnabled_) {
                // ルートモーション有効時はアニメーションの移動量が
                // 位置を動かすため、入力速度では動かさない。
                position_.x += direction.x / length * parameters.speed *
                               deltaTime;
                position_.z += direction.z / length * parameters.speed *
                               deltaTime;
                Arena::ResolveCollision(
                    position_, type_ == EnemyType::Heavy ? 0.85f : 0.55f);
                const float groundHeight = Arena::SupportHeight(
                    position_.x, position_.z, position_.y);
                if (groundHeight <= position_.y + 0.55f) {
                    position_.y = groundHeight;
                }
            }
            // モデルの正面が進行方向と180度ずれているためπを足す。
            yaw_ = std::atan2(direction.x, direction.z) + DX_PI_F;
        }
    }
    if (parameters.attackTrigger) {
        attackWindupTimer_ = 0.6f;
    } else if (attackWindupTimer_ > 0.0f) {
        attackWindupTimer_ =
            std::max(0.0f, attackWindupTimer_ - deltaTime);
    }
    AnimatorParameters evaluated = parameters;
    evaluated.isAttacking = attackWindupTimer_ > 0.0f;
    UpdateAnimator(deltaTime, evaluated);
    UpdateAnimation(deltaTime);
}

Enemy::AnimationPreviewInfo Enemy::GetAnimationPreviewInfo() const
{
    AnimationPreviewInfo info;
    info.stateName = AnimatorStateName(animator_.GetState());
    info.previousStateName = AnimatorStateName(previousAnimatorState_);
    info.stateTimeSeconds = animator_.GetStateTimeSeconds();
    info.clipTimeSeconds = animationTime_;
    info.clipDurationSeconds = attachedAnimationTotalTime_;
    info.blendRate = blendRate_;
    info.speed = lastAnimatorParameters_.speed;
    info.moveInput = lastAnimatorParameters_.moveInput;
    info.isGrounded = lastAnimatorParameters_.isGrounded;
    info.isAttacking = lastAnimatorParameters_.isAttacking;
    info.isLooping = isAnimationLooping_;
    info.hasAnimation = attachedAnimationIndex_ != -1;
    const AnimationClip& clip =
        animationClips_[static_cast<size_t>(currentAnimation_)];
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

void Enemy::UpdatePreviewAnimation(int animationIndex, float deltaTime)
{
    if (animationIndex >= 0 &&
        animationIndex < static_cast<int>(EnemyAnimation::Count)) {
        const EnemyAnimation animation =
            static_cast<EnemyAnimation>(animationIndex);
        animator_.Reset(animation == EnemyAnimation::Move
                            ? AnimatorState::Move
                            : animation == EnemyAnimation::Attack
                                  ? AnimatorState::Attack
                                  : AnimatorState::Idle);
        PlayAnimation(animation, animation != EnemyAnimation::Attack);
    }
    UpdateAnimation(deltaTime);
}

void Enemy::SetAnimationBlendPreview(AnimatorState fromState,
                                     AnimatorState toState, float blendRate)
{
    const EnemyAnimation fromAnimation = ToEnemyAnimation(fromState);
    const EnemyAnimation toAnimation = ToEnemyAnimation(toState);
    if (currentAnimation_ != toAnimation ||
        previousAnimation_ != fromAnimation ||
        previousAttachedAnimationIndex_ == -1) {
        // 同じアニメーションの付け直し防止を避けるため、遷移元を
        // 一度別ステート経由で付けてから遷移先を重ねる。
        if (currentAnimation_ == fromAnimation) {
            PlayAnimation(toAnimation, true, 1.0f);
        }
        PlayAnimation(fromAnimation, true, 0.0f);
        PlayAnimation(toAnimation, true, 1.0f);
    }
    isBlendRateManual_ = true;
    blendRate_ = std::clamp(blendRate, 0.0f, 1.0f);
    previousAnimatorState_ = fromState;
}

void Enemy::ClearAnimationBlendPreview()
{
    isBlendRateManual_ = false;
    blendRate_ = 1.0f;
}

void Enemy::UpdateAnimation(float deltaTime)
{
    const AnimationClip& clip = animationClips_[static_cast<size_t>(currentAnimation_)];
    animationTime_ += deltaTime * clip.playbackSpeed * playbackSpeedScale_;
    if (!isBlendRateManual_) {
        blendRate_ = blendDurationSeconds_ <= 0.0f
                         ? 1.0f
                         : std::min(1.0f, blendRate_ + deltaTime /
                                                           blendDurationSeconds_);
    }

    float totalTime = attachedAnimationTotalTime_;
    if (totalTime <= 0.0f && directAnimationModelHandle_ != -1) {
        totalTime = MV1GetAnimTotalTime(directAnimationModelHandle_, 0);
    }
    if (totalTime > 0.0f) {
        animationTime_ = isAnimationLooping_
                             ? std::fmod(animationTime_, totalTime)
                             : std::min(animationTime_, totalTime);
    }

    if (attachedAnimationIndex_ != -1 && modelHandle_ != -1) {
        MV1SetAttachAnimTime(modelHandle_, attachedAnimationIndex_, animationTime_);
        const float easedBlend =
            blendRate_ * blendRate_ * (3.0f - 2.0f * blendRate_);
        MV1SetAttachAnimBlendRate(modelHandle_, attachedAnimationIndex_,
                                  easedBlend);
    }
    if (previousAttachedAnimationIndex_ != -1 && modelHandle_ != -1) {
        previousAnimationTime_ += deltaTime * previousPlaybackSpeed_;
        if (previousAttachedAnimationTotalTime_ > 0.0f) {
            previousAnimationTime_ =
                isPreviousAnimationLooping_
                    ? std::fmod(previousAnimationTime_,
                                previousAttachedAnimationTotalTime_)
                    : std::min(previousAnimationTime_,
                               previousAttachedAnimationTotalTime_);
        }
        MV1SetAttachAnimTime(modelHandle_, previousAttachedAnimationIndex_,
                             previousAnimationTime_);
        const float easedBlend =
            blendRate_ * blendRate_ * (3.0f - 2.0f * blendRate_);
        MV1SetAttachAnimBlendRate(modelHandle_,
                                  previousAttachedAnimationIndex_,
                                  1.0f - easedBlend);
        if (blendRate_ >= 1.0f && !isBlendRateManual_) {
            MV1DetachAnim(modelHandle_, previousAttachedAnimationIndex_);
            previousAttachedAnimationIndex_ = -1;
        }
    }
    // 腰の移動を正規化し、足が地面から離れないよう補正する。
    {
        const EnemyTuning& enemyTuning = tuningConfig_->GetValues().enemy;
        const EnemyTypeTuning& correctionTypeTuning =
            type_ == EnemyType::Heavy
                ? enemyTuning.heavy
                : (type_ == EnemyType::Shooter ? enemyTuning.shooter
                                               : enemyTuning.melee);
        const float modelYaw =
            yaw_ + enemyTuning.yawOffsetDegrees * DX_PI_F / 180.0f;
        const bool hasAnimation =
            attachedAnimationIndex_ != -1 && modelHandle_ != -1;
        const VECTOR targetCorrection =
            hasAnimation
                ? CalculateRootMotionCorrection(
                      modelHandle_, clip.boneMatch,
                      correctionTypeTuning.scale, modelYaw,
                      isRootMotionVertical_)
                : VGet(0.0f, 0.0f, 0.0f);
        rootMotionCorrection_ = SmoothRootMotionCorrection(
            rootMotionCorrection_, targetCorrection, deltaTime);
        // ルートモーション有効時は腰の移動量の差分を位置へ加算する。
        // 描画側では同じ分を差し引いているため二重に動かない。
        const VECTOR rawDeviation =
            hasAnimation
                ? CalculateRootMotionRawDeviation(
                      modelHandle_, clip.boneMatch,
                      correctionTypeTuning.scale, modelYaw)
                : VGet(0.0f, 0.0f, 0.0f);
        const VECTOR rootDelta = rootMotionTracker_.Update(
            rawDeviation, animationTime_, isAnimationLooping_, blendRate_,
            isRootMotionEnabled_ && hasAnimation, isRootMotionVertical_,
            rootMotionScale_);
        if (rootDelta.x != 0.0f || rootDelta.y != 0.0f ||
            rootDelta.z != 0.0f) {
            position_ = VAdd(position_, rootDelta);
            if (!isAirborne_) {
                const float groundHeight = Arena::SupportHeight(
                    position_.x, position_.z, position_.y);
                if (groundHeight <= position_.y + 0.55f &&
                    position_.y < groundHeight) {
                    position_.y = groundHeight;
                }
            }
            if (position_.y < 0.0f && !isAirborne_) {
                position_.y = 0.0f;
            }
            Arena::ResolveCollision(
                position_, type_ == EnemyType::Heavy ? 0.85f : 0.55f);
        }
    }
    // アニメーション適用後に揺れものを重ねる。直接描画の共有ハンドルには
    // 触らない。設定が無ければ何もしない。
    if (directAnimationModelHandle_ == -1 && modelHandle_ != -1) {
        const EnemyTuning& tuning = tuningConfig_->GetValues().enemy;
        const EnemyTypeTuning& typeTuning =
            type_ == EnemyType::Heavy
                ? tuning.heavy
                : (type_ == EnemyType::Shooter ? tuning.shooter
                                               : tuning.melee);
        const VECTOR forward = VGet(std::sin(yaw_), 0.0f, std::cos(yaw_));
        const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
        VECTOR drawPosition = position_;
        drawPosition = VAdd(drawPosition, VScale(right, typeTuning.offset.x));
        drawPosition.y += typeTuning.offset.y;
        drawPosition = VAdd(drawPosition, VScale(forward, typeTuning.offset.z));
        springBones_.Update(modelHandle_, tuning.springBones, deltaTime,
                            drawPosition,
                            yaw_ + tuning.yawOffsetDegrees * DX_PI_F /
                                       180.0f,
                            typeTuning.scale,
                            VSize(VSub(targetPosition_, position_)));
    }
}
