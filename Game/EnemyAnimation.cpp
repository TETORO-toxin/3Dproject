/// @file EnemyAnimation.cpp
/// @brief 敵アニメーションの読み込みと再生。

#include "Enemy.h"

#include <cmath>

#include "../Sys/AssetManager.h"
#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"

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

void Enemy::PlayAnimation(EnemyAnimation animation, bool isLooping)
{
    if (animation == currentAnimation_ && attachedAnimationIndex_ != -1) {
        isAnimationLooping_ = isLooping;
        return;
    }

    if (attachedAnimationIndex_ != -1 && modelHandle_ != -1) {
        MV1DetachAnim(modelHandle_, attachedAnimationIndex_);
        attachedAnimationIndex_ = -1;
    }
    directAnimationModelHandle_ = -1;
    currentAnimation_ = animation;
    animationTime_ = 0.0f;
    isAnimationLooping_ = isLooping;
    attachedAnimationTotalTime_ = 0.0f;

    const AnimationClip& clip = animationClips_[static_cast<size_t>(animation)];
    if (clip.modelHandle == -1 || modelHandle_ == -1) {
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
    MV1SetAttachAnimBlendRate(modelHandle_, attachedAnimationIndex_, 1.0f);
}

void Enemy::UpdatePreviewAnimation(int animationIndex, float deltaTime)
{
    if (animationIndex >= 0 &&
        animationIndex < static_cast<int>(EnemyAnimation::Count)) {
        const EnemyAnimation animation =
            static_cast<EnemyAnimation>(animationIndex);
        PlayAnimation(animation, animation != EnemyAnimation::Attack);
    }
    UpdateAnimation(deltaTime);
}

void Enemy::UpdateAnimation(float deltaTime)
{
    const AnimationClip& clip = animationClips_[static_cast<size_t>(currentAnimation_)];
    animationTime_ += deltaTime * clip.playbackSpeed;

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
