/// @file PlayerModel.cpp
/// @brief プレイヤーモデルとアニメーションの読み込み・解放。

#include "Player.h"

#include "../Sys/AssetManager.h"
#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"

namespace {

/// @brief 設定からアニメーション種別ごとのファイルと再生時間を選ぶ。
const AnimationTuning& AnimationSourceFor(const PlayerTuning& tuning,
                                          PlayerAnimation animation)
{
    switch (animation) {
    case PlayerAnimation::Move:
        return tuning.move;
    case PlayerAnimation::Jump:
        return tuning.jump;
    case PlayerAnimation::Dodge:
        return tuning.dodge;
    case PlayerAnimation::Aim:
        return tuning.aim;
    case PlayerAnimation::Shoot:
        return tuning.shoot;
    case PlayerAnimation::CoinThrow:
        return tuning.coinThrow;
    case PlayerAnimation::Reload:
        return tuning.reload;
    case PlayerAnimation::Idle:
    case PlayerAnimation::Count:
    default:
        return tuning.idle;
    }
}

} // namespace

Player::Player(AssetManager& assetManager, const TuningConfig& tuningConfig)
    : tuningConfig_(&tuningConfig)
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
    const PlayerTuning& tuning = tuningConfig_->GetValues().player;
    baseModelHandle_ = assetManager.LoadModel(
        tuningConfig_->ResolveAssetPath(tuning.modelPath));
    modelBounds_ = ModelBounds::Measure(baseModelHandle_);

    // 銃モデルは任意。空欄や読み込み失敗時はコード描画の銃へ戻す。
    const std::string& gunModelPath = tuningConfig_->GetValues().gun.modelPath;
    gunModelHandle_ =
        gunModelPath.empty()
            ? -1
            : assetManager.LoadModel(
                  tuningConfig_->ResolveAssetPath(gunModelPath));

    constexpr PlayerAnimation kAnimations[] = {
        PlayerAnimation::Idle, PlayerAnimation::Move, PlayerAnimation::Jump,
        PlayerAnimation::Dodge, PlayerAnimation::Aim,
        PlayerAnimation::Shoot, PlayerAnimation::CoinThrow,
        PlayerAnimation::Reload,
    };
    for (const PlayerAnimation animation : kAnimations) {
        const AnimationTuning& source = AnimationSourceFor(tuning, animation);
        AnimationClip& clip = animationClips_[static_cast<size_t>(animation)];
        if (source.path.empty()) {
            // 空欄は「アニメーション無し」の明示指定（VRM取込時など）。
            continue;
        }
        const int modelHandle = assetManager.LoadModel(
            tuningConfig_->ResolveAssetPath(source.path));
        if (modelHandle == -1 || MV1GetAnimNum(modelHandle) == 0) {
            DebugLog::Write("Player: アニメーションを使えない path=%s\n",
                            source.path.c_str());
            continue;
        }
        clip.modelHandle = modelHandle;
        clip.durationSeconds = source.durationSeconds;
        clip.path = source.path;
        // 本体とボーン名を照合する。別リグのアニメーションを直接
        // 入れた場合は、Tポーズのまま浮いたり震えたりするため使わない。
        clip.boneMatch =
            EvaluateAnimationBoneMatch(baseModelHandle_, modelHandle);
        DebugLog::Write(
            "Player: アニメーション読み込み成功 path=%s bones=%d/%d usable=%s\n",
            source.path.c_str(), clip.boneMatch.matchedCount,
            clip.boneMatch.totalCount,
            clip.boneMatch.isUsable ? "YES" : "NO");
        if (!clip.boneMatch.isUsable) {
            DebugLog::Write(
                "Player: ボーン名が合っていないため動きません path=%s "
                "「Mixamoアニメーションを入れる」から取り込んでください\n",
                source.path.c_str());
        }
    }
}

namespace {

/// @brief 設定とモデル実寸からプレイヤーのカプセル寸法を決める。
ModelBounds::FittedCapsule FittedPlayerCapsule(
    const PlayerTuning& tuning, const ModelBounds::Bounds& bounds)
{
    ModelBounds::FittedCapsule fitted;
    fitted.radius = tuning.capsuleRadius;
    fitted.height = tuning.capsuleHeight;
    fitted.topOffset = tuning.capsuleHeight;
    if (tuning.capsuleAutoFit && bounds.isValid) {
        fitted = ModelBounds::Fit(bounds, tuning.scale, tuning.offset.y,
                                  tuning.capsuleRadius,
                                  tuning.capsuleHeight);
    }
    return fitted;
}

} // namespace

float Player::GetCapsuleRadius() const
{
    return FittedPlayerCapsule(tuningConfig_->GetValues().player,
                               modelBounds_)
        .radius;
}

float Player::GetCapsuleHeight() const
{
    return FittedPlayerCapsule(tuningConfig_->GetValues().player,
                               modelBounds_)
        .height;
}

float Player::GetModelTopOffset() const
{
    return FittedPlayerCapsule(tuningConfig_->GetValues().player,
                               modelBounds_)
        .topOffset;
}
