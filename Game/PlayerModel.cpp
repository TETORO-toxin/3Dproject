/// @file PlayerModel.cpp
/// @brief プレイヤーモデルとアニメーションの読み込み・解放。

#include "Player.h"

#include <algorithm>
#include <cmath>

#include "../Sys/AssetManager.h"
#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"
#include "SceneLighting.h"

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
    case PlayerAnimation::Dash:
        return tuning.dash;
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
    // 上半身は複製モデル側に付いているため、そちらで解除して破棄する。
    if (baseModelHandle_ != -1) {
        const int attachIndices[] = {
            lowerAnimation_.currentAttachIndex,
            lowerAnimation_.previousAttachIndex,
        };
        for (const int attachIndex : attachIndices) {
            if (attachIndex != -1) {
                MV1DetachAnim(baseModelHandle_, attachIndex);
            }
        }
    }
    const int upperTarget = upperPoseModelHandle_ != -1
                                ? upperPoseModelHandle_
                                : baseModelHandle_;
    if (upperTarget != -1) {
        const int attachIndices[] = {
            upperAnimation_.currentAttachIndex,
            upperAnimation_.previousAttachIndex,
        };
        for (const int attachIndex : attachIndices) {
            if (attachIndex != -1) {
                MV1DetachAnim(upperTarget, attachIndex);
            }
        }
    }
    if (upperPoseModelHandle_ != -1) {
        MV1DeleteModel(upperPoseModelHandle_);
        upperPoseModelHandle_ = -1;
    }
}

void Player::LoadModelAndAnimations(AssetManager& assetManager)
{
    const PlayerTuning& tuning = tuningConfig_->GetValues().player;
    baseModelHandle_ = assetManager.LoadModel(
        tuningConfig_->ResolveAssetPath(tuning.modelPath));
    modelBounds_ = ModelBounds::Measure(baseModelHandle_);
    // 上半身アニメーションはこの複製で評価し、胸から上のボーンだけを
    // 本体へ写す。全身ブレンドだと移動側と半々になり、構えた腕が
    // 歩行の腕振りへ引かれて変な方向を向くため。
    if (baseModelHandle_ != -1) {
        upperPoseModelHandle_ = MV1DuplicateModel(baseModelHandle_);
    }

    // 銃モデルは任意。空欄や読み込み失敗時はコード描画の銃へ戻す。
    const std::string& gunModelPath = tuningConfig_->GetValues().gun.modelPath;
    gunModelHandle_ =
        gunModelPath.empty()
            ? -1
            : assetManager.LoadModel(
                  tuningConfig_->ResolveAssetPath(gunModelPath));
    // 向き・大きさ・グリップ位置の自動フィットに使う実寸。
    gunBounds_ = ModelBounds::Measure(gunModelHandle_);
    if (gunBounds_.isValid && gunModelHandle_ != -1) {
        // メッシュ範囲はフレーム変換を含まない。FBXの単位変換などで
        // ルートフレームに100倍などが入っていると、描画される大きさと
        // 測った実寸がその倍率だけずれて銃が巨大になる。回転のない
        // 一様スケール＋平行移動だけなら範囲へ取り込んで一致させる。
        const MATRIX root = MV1GetFrameLocalWorldMatrix(gunModelHandle_, 0);
        const float scaleX = std::sqrt(root.m[0][0] * root.m[0][0] +
                                       root.m[0][1] * root.m[0][1] +
                                       root.m[0][2] * root.m[0][2]);
        const float scaleY = std::sqrt(root.m[1][0] * root.m[1][0] +
                                       root.m[1][1] * root.m[1][1] +
                                       root.m[1][2] * root.m[1][2]);
        const float scaleZ = std::sqrt(root.m[2][0] * root.m[2][0] +
                                       root.m[2][1] * root.m[2][1] +
                                       root.m[2][2] * root.m[2][2]);
        const float frameScale = std::max({scaleX, scaleY, scaleZ});
        const float offDiagonal =
            std::max({std::abs(root.m[0][1]), std::abs(root.m[0][2]),
                      std::abs(root.m[1][0]), std::abs(root.m[1][2]),
                      std::abs(root.m[2][0]), std::abs(root.m[2][1])});
        const bool uniformScale =
            frameScale > 0.0001f && root.m[0][0] > 0.0f &&
            root.m[1][1] > 0.0f && root.m[2][2] > 0.0f &&
            std::abs(scaleX - frameScale) < frameScale * 0.05f &&
            std::abs(scaleY - frameScale) < frameScale * 0.05f &&
            std::abs(scaleZ - frameScale) < frameScale * 0.05f &&
            offDiagonal < frameScale * 0.01f;
        if (uniformScale &&
            (std::abs(frameScale - 1.0f) > 0.001f ||
             std::abs(root.m[3][0]) > 0.001f ||
             std::abs(root.m[3][1]) > 0.001f ||
             std::abs(root.m[3][2]) > 0.001f)) {
            gunBounds_.minimum = VAdd(
                VScale(gunBounds_.minimum, frameScale),
                VGet(root.m[3][0], root.m[3][1], root.m[3][2]));
            gunBounds_.maximum = VAdd(
                VScale(gunBounds_.maximum, frameScale),
                VGet(root.m[3][0], root.m[3][1], root.m[3][2]));
        }
    }

    // 後入れテクスチャ: エディタで付けた画像を、順にモデルの
    // テクスチャ枠へ差し替える。枠が無いモデルでは付けられないため
    // ログへ残す（モデル横へ参照名で置いた画像が通常経路で読まれる）。
    if (gunModelHandle_ != -1) {
        const std::vector<std::string>& texturePaths =
            tuningConfig_->GetValues().gun.texturePaths;
        const int textureCount = MV1GetTextureNum(gunModelHandle_);
        for (size_t i = 0; i < texturePaths.size(); ++i) {
            const std::string resolved =
                tuningConfig_->ResolveAssetPath(texturePaths[i]);
            const int graphHandle = LoadGraph(resolved.c_str());
            if (graphHandle == -1) {
                DebugLog::Write(
                    "Player: 銃テクスチャの読み込みに失敗 path=%s\n",
                    resolved.c_str());
                continue;
            }
            if (static_cast<int>(i) < textureCount) {
                MV1SetTextureGraphHandle(gunModelHandle_,
                                         static_cast<int>(i),
                                         graphHandle, FALSE);
                DebugLog::Write(
                    "Player: 銃テクスチャを差し替え slot=%d path=%s\n",
                    static_cast<int>(i), resolved.c_str());
            } else {
                DebugLog::Write(
                    "Player: 銃モデルにテクスチャ枠がありません "
                    "slot=%d textures=%d path=%s\n",
                    static_cast<int>(i), textureCount, resolved.c_str());
            }
        }
    }

    // WIPEOUTのモノクロ複製を読み込み時に済ませ、演出開始で
    // 固まらないようにする。
    SceneLighting::PrewarmMonochromeTextures(baseModelHandle_);
    SceneLighting::PrewarmMonochromeTextures(gunModelHandle_);

    constexpr PlayerAnimation kAnimations[] = {
        PlayerAnimation::Idle, PlayerAnimation::Move, PlayerAnimation::Jump,
        PlayerAnimation::Dodge, PlayerAnimation::Aim,
        PlayerAnimation::Shoot, PlayerAnimation::CoinThrow,
        PlayerAnimation::Reload, PlayerAnimation::Dash,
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
        // 装着した瞬間にモデルが飛んで見えなくなるクリップは
        // ここで無効化し、静止ポーズ表示へ倒す。
        ValidateAnimationPose(baseModelHandle_, modelHandle, false,
                              clip.boneMatch);
        DebugLog::Write(
            "Player: アニメーション読み込み成功 path=%s bones=%d/%d "
            "usable=%s scaleCorrection=%.4f skeletonRatio=%.4f "
            "baseSize=%.4f animSize=%.4f segments=%d "
            "poseChecked=%s poseValid=%s spreadRatio=%.4f "
            "hipsOffsetRate=%.4f frameScaleRatio=%.4f\n",
            source.path.c_str(), clip.boneMatch.matchedCount,
            clip.boneMatch.totalCount,
            clip.boneMatch.isUsable ? "YES" : "NO",
            clip.boneMatch.animationScaleCorrection,
            clip.boneMatch.skeletonSizeRatio,
            clip.boneMatch.baseSkeletonSize,
            clip.boneMatch.animationSkeletonSize,
            clip.boneMatch.measuredSegmentCount,
            clip.boneMatch.isPoseChecked ? "YES" : "NO",
            clip.boneMatch.isPoseValid ? "YES" : "NO",
            clip.boneMatch.boneSpreadRatio,
            clip.boneMatch.hipsOffsetRate,
            clip.boneMatch.frameScaleRatio);
        if (clip.boneMatch.isPoseChecked && !clip.boneMatch.isPoseValid) {
            DebugLog::Write(
                "Player: 装着後の姿勢が異常なため静止ポーズで表示します "
                "path=%s attachedHips=%.3f,%.3f,%.3f "
                "restHips=%.3f,%.3f,%.3f attachedSpread=%.4f "
                "restSpread=%.4f\n",
                source.path.c_str(),
                clip.boneMatch.attachedHipsModelPosition.x,
                clip.boneMatch.attachedHipsModelPosition.y,
                clip.boneMatch.attachedHipsModelPosition.z,
                clip.boneMatch.restHipsModelPosition.x,
                clip.boneMatch.restHipsModelPosition.y,
                clip.boneMatch.restHipsModelPosition.z,
                clip.boneMatch.attachedBoneSpread,
                clip.boneMatch.restBoneSpread);
        } else if (!clip.boneMatch.isUsable) {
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

int Player::GetAirCoinPositions(VECTOR* positions, int maxCount) const
{
    int count = 0;
    if (positions == nullptr || maxCount <= 0) {
        return count;
    }
    for (const Coin& coin : coins_) {
        if (!coin.isAlive || coin.isPlaced) {
            continue;
        }
        if (count >= maxCount) {
            break;
        }
        positions[count++] = coin.position;
    }
    return count;
}
