/// @file PlayerModel.cpp
/// @brief プレイヤーモデルとアニメーションの読み込み・解放。

#include "Player.h"

#include "../Sys/AssetManager.h"
#include "../Sys/DebugLog.h"

namespace {

/// @brief アニメーション種別ごとのファイルと再生時間。
/// @details 各MV1にはモーションが1つだけ入っており、再生時間はモデル本来の
///          総時間ではなく、見た目の速度に合わせて調整した値を使う。
struct AnimationSource {
    PlayerAnimation animation;
    const char* path;
    float durationSeconds;
};

constexpr AnimationSource kAnimationSources[] = {
    // 待機と移動はそのままだと速く見えるため、再生時間を伸ばして落ち着かせる。
    {PlayerAnimation::Idle, "assets/models/mirai_Idle.mv1", 2.0f},
    {PlayerAnimation::Move, "assets/models/mirai_move2.mv1", 2.0f},
    {PlayerAnimation::Jump, "assets/models/mirai_jump.mv1", 0.65f},
    {PlayerAnimation::Dodge, "assets/models/mirai_dodge.mv1", 0.45f},
    {PlayerAnimation::Aim, "assets/models/mirai_Aim.mv1", 1.0f},
};

} // namespace

Player::Player(AssetManager& assetManager)
{
    LoadModelAndAnimations(assetManager);
    PlayAnimation(PlayerAnimation::Idle, true, AnimationLayer::Lower);
}

Player::~Player()
{
    // モデル本体はAssetManager所有のため、アタッチ解除だけを行う。
    if (baseModelHandle_ == -1) {
        return;
    }
    const int attachIndices[] = {
        lowerAnimation_.currentAttachIndex,
        lowerAnimation_.previousAttachIndex,
        upperAnimation_.currentAttachIndex,
        upperAnimation_.previousAttachIndex,
    };
    for (const int attachIndex : attachIndices) {
        if (attachIndex != -1) {
            MV1DetachAnim(baseModelHandle_, attachIndex);
        }
    }
}

void Player::LoadModelAndAnimations(AssetManager& assetManager)
{
    baseModelHandle_ = assetManager.LoadModel("assets/models/mirai2.mv1");

    for (const AnimationSource& source : kAnimationSources) {
        AnimationClip& clip = animationClips_[static_cast<size_t>(source.animation)];
        const int modelHandle = assetManager.LoadModel(source.path);
        if (modelHandle == -1 || MV1GetAnimNum(modelHandle) == 0) {
            DebugLog::Write("Player: アニメーションを使えない path=%s\n", source.path);
            continue;
        }
        clip.modelHandle = modelHandle;
        clip.durationSeconds = source.durationSeconds;
    }
}
