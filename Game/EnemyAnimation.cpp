/// @file EnemyAnimation.cpp
/// @brief 敵アニメーションの読み込みと再生。

#include "Enemy.h"

#include <algorithm>
#include <cmath>

#include "../Sys/AssetManager.h"
#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"
#include "Arena.h"

#include <cstdint>
#include <string>
#include <unordered_map>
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
    // 被弾・ダウン・死亡は従来ファイルが無いため、設定されたときだけ使う。
    {EnemyAnimation::Hit, "", "", 1.0f},
    {EnemyAnimation::Down, "", "", 1.0f},
    {EnemyAnimation::Death, "", "", 1.0f},
};

/// @brief 敵共通アニメーションから種別ごとの設定を選ぶ。
const AnimationTuning& CommonAnimationTuningFor(
    const EnemyTuning& tuning, EnemyAnimation animation)
{
    switch (animation) {
    case EnemyAnimation::Move:
        return tuning.move;
    case EnemyAnimation::Attack:
        return tuning.attack;
    case EnemyAnimation::Hit:
        return tuning.hit;
    case EnemyAnimation::Down:
        return tuning.down;
    case EnemyAnimation::Death:
        return tuning.death;
    case EnemyAnimation::Idle:
    case EnemyAnimation::Count:
    default:
        return tuning.idle;
    }
}

/// @brief 種類別アニメーションから種別ごとの設定を選ぶ。
const AnimationTuning& TypeAnimationTuningFor(
    const EnemyTypeTuning& tuning, EnemyAnimation animation)
{
    switch (animation) {
    case EnemyAnimation::Move:
        return tuning.animations.move;
    case EnemyAnimation::Attack:
        return tuning.animations.attack;
    case EnemyAnimation::Hit:
        return tuning.animations.hit;
    case EnemyAnimation::Down:
        return tuning.animations.down;
    case EnemyAnimation::Death:
        return tuning.animations.death;
    case EnemyAnimation::Idle:
    case EnemyAnimation::Count:
    default:
        return tuning.animations.idle;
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
    case AnimatorState::Shoot:
        return EnemyAnimation::Attack;
    case AnimatorState::Hit:
        return EnemyAnimation::Hit;
    case AnimatorState::Down:
        return EnemyAnimation::Down;
    case AnimatorState::Death:
        return EnemyAnimation::Death;
    case AnimatorState::Idle:
    case AnimatorState::Jump:
    case AnimatorState::Dodge:
    case AnimatorState::Count:
    default:
        return EnemyAnimation::Idle;
    }
}

/// @brief ログ用の敵種類名。
const char* EnemyTypeLogName(EnemyType type)
{
    switch (type) {
    case EnemyType::Shooter:
        return "shooter";
    case EnemyType::Heavy:
        return "heavy";
    case EnemyType::Shield:
        return "shield";
    case EnemyType::Boss:
        return "boss";
    case EnemyType::Melee:
    default:
        return "melee";
    }
}

/// @brief ログ用のアニメーションスロット名。
const char* EnemyAnimationLogName(EnemyAnimation animation)
{
    switch (animation) {
    case EnemyAnimation::Move:
        return "move";
    case EnemyAnimation::Attack:
        return "attack";
    case EnemyAnimation::Hit:
        return "hit";
    case EnemyAnimation::Down:
        return "down";
    case EnemyAnimation::Death:
        return "death";
    case EnemyAnimation::Idle:
    case EnemyAnimation::Count:
    default:
        return "idle";
    }
}

} // namespace

float Enemy::ClipDurationSeconds(EnemyAnimation animation) const
{
    const AnimationClip& clip =
        animationClips_[static_cast<size_t>(animation)];
    if (clip.modelHandle == -1 || !clip.boneMatch.isUsable ||
        clip.playbackSpeed <= 0.0f ||
        MV1GetAnimNum(clip.modelHandle) <= 0) {
        return 0.0f;
    }
    const float totalTime = MV1GetAnimTotalTime(clip.modelHandle, 0);
    if (totalTime <= 0.0f) {
        return 0.0f;
    }
    // アニメーター側の再生速度も掛かるため、実時間へ換算する。
    const CharacterAnimatorTuning& animator = AnimatorTuning();
    const float stateSpeed =
        animation == EnemyAnimation::Attack
            ? animator.attack.playbackSpeed
            : animation == EnemyAnimation::Death
                  ? animator.death.playbackSpeed
                  : 1.0f;
    const float speed = clip.playbackSpeed *
                        std::clamp(stateSpeed, 0.01f, 10.0f);
    return speed > 0.0f ? totalTime / speed : 0.0f;
}

float Enemy::DeathGroundOffsetY() const
{
    if (!isDead_) {
        return 0.0f;
    }
    const float offset = std::clamp(TypeTuning().deathGroundOffset,
                                    -2.0f, 2.0f);
    if (offset == 0.0f) {
        return 0.0f;
    }
    // 倒れ切るまでの間に滑らかに効かせ、死亡した瞬間に跳ねないように
    // する。クリップが無い場合は倒れた姿勢として全量を効かせる。
    const float progress =
        deathDuration_ > 0.0f
            ? std::clamp(1.0f - deathTimer_ / deathDuration_, 0.0f, 1.0f)
            : 1.0f;
    const float rate = std::clamp(progress / 0.7f, 0.0f, 1.0f);
    const float eased = rate * rate * (3.0f - 2.0f * rate);
    return offset * eased;
}

float Enemy::DownGroundOffsetY() const
{
    if (isDead_ || downTimer_ <= 0.0f) {
        return 0.0f;
    }
    const float offset = std::clamp(TypeTuning().downGroundOffset,
                                    -2.0f, 2.0f);
    if (offset == 0.0f) {
        return 0.0f;
    }
    // ダウンの入り（倒れる間）と終わり（起き上がる間）に滑らかに
    // 効かせ、状態が切り替わった瞬間に跳ねないようにする。
    const float elapsed = downDuration_ > downTimer_
                              ? downDuration_ - downTimer_
                              : 0.0f;
    const float rate = std::clamp(
        std::min(elapsed / 0.5f, downTimer_ / 0.5f), 0.0f, 1.0f);
    const float eased = rate * rate * (3.0f - 2.0f * rate);
    return offset * eased;
}

float Enemy::AnimationScaleCorrection() const
{
    if (attachedAnimationIndex_ == -1) {
        return 1.0f;
    }
    const float currentCorrection =
        animationClips_[static_cast<size_t>(currentAnimation_)]
            .boneMatch.animationScaleCorrection;
    if (previousAttachedAnimationIndex_ == -1) {
        return SanitizeAnimationScaleCorrection(currentCorrection);
    }
    const float previousCorrection =
        animationClips_[static_cast<size_t>(previousAnimation_)]
            .boneMatch.animationScaleCorrection;
    // 姿勢のブレンドと同じ滑らかさで倍率も混ぜる。骨の平行移動は
    // 線形に混ざるため、補正の逆数を混ぜる形にしないと、単位違いの
    // 大きい遷移で途中だけ数倍に膨らんで見えなくなる。
    const float rate = std::clamp(blendRate_, 0.0f, 1.0f);
    const float eased = rate * rate * (3.0f - 2.0f * rate);
    return BlendAnimationScaleCorrection(previousCorrection,
                                         currentCorrection, eased);
}

void Enemy::LoadAnimations(AssetManager& assetManager)
{
    const EnemyTuning& tuning = tuningConfig_->GetValues().enemy;
    const EnemyTypeTuning& typeTuning = TypeTuning();
    for (const AnimationSource& source : kAnimationSources) {
        // 種類別スロットがあればそれを、空欄なら敵共通スロットを使う。
        const AnimationTuning& typeAnimation =
            TypeAnimationTuningFor(typeTuning, source.animation);
        const bool isTypeAnimation = !typeAnimation.path.empty();
        const AnimationTuning& animationTuning =
            isTypeAnimation
                ? typeAnimation
                : CommonAnimationTuningFor(tuning, source.animation);
        AnimationClip& clip = animationClips_[static_cast<size_t>(source.animation)];
        // 共通スロットも空欄の場合は「アニメーション無し」。
        // 種類別を指定した場合は別モデルの代替を勝手に付けない。
        std::vector<std::string> candidates;
        if (!animationTuning.path.empty()) {
            candidates.push_back(
                tuningConfig_->ResolveAssetPath(animationTuning.path));
            if (!isTypeAnimation) {
                candidates.push_back(source.fallbackPath);
                candidates.push_back(source.variantPath);
            }
        }
        clip.modelHandle =
            candidates.empty()
                ? -1
                : assetManager.LoadFirstAvailableModel(candidates);
        clip.playbackSpeed = source.playbackSpeed;
        clip.path = animationTuning.path;
        // ボーン照合と姿勢検証は本体モデル×アニメーションの組で
        // 結果が決まる。出現のたびに全フレーム走査と一時アタッチを
        // 繰り返すと固まるため、組ごとに1回だけ計算して共有する。
        // キーはAssetManagerが所有し続けるハンドルだけを使う。
        static std::unordered_map<std::int64_t, AnimationBoneMatch>
            boneMatchCache;
        const std::int64_t boneMatchKey =
            (static_cast<std::int64_t>(baseModelHandle_) << 32) |
            static_cast<std::uint32_t>(clip.modelHandle);
        const auto cachedMatch = boneMatchCache.find(boneMatchKey);
        const bool isBoneMatchCached =
            clip.modelHandle != -1 && baseModelHandle_ != -1 &&
            cachedMatch != boneMatchCache.end();
        if (isBoneMatchCached) {
            clip.boneMatch = cachedMatch->second;
        } else if (clip.modelHandle != -1 && modelHandle_ != -1) {
            clip.boneMatch =
                EvaluateAnimationBoneMatch(modelHandle_, clip.modelHandle);
            // 装着した瞬間にモデルが飛んで見えなくなるクリップは
            // ここで無効化し、静止ポーズ表示へ倒す。
            ValidateAnimationPose(modelHandle_, clip.modelHandle, true,
                                  clip.boneMatch);
            if (!animationTuning.path.empty()) {
                DebugLog::Write(
                    "Enemy: ボーン照合 type=%s slot=%s path=%s "
                    "bones=%d/%d normalizedBones=%d/%d "
                    "baseFrames=%d animFrames=%d usable=%s "
                    "scaleCorrection=%.4f "
                    "skeletonRatio=%.4f baseSize=%.4f animSize=%.4f "
                    "segments=%d poseChecked=%s poseValid=%s "
                    "spreadRatio=%.4f hipsOffsetRate=%.4f "
                    "frameScaleRatio=%.4f rawSpreadStart=%.4f "
                    "rawSpreadMiddle=%.4f rawFrameStart=%.4f "
                    "rawFrameMiddle=%.4f animNum=%d totalTime=%.3f "
                    "poseChange=%.4f nameCheck=%s poseStatic=%s "
                    "armAngle=%.2f armDrive=%s armMappings=%d "
                    "baseHipsFrame=%s animHipsFrame=%s\n",
                    EnemyTypeLogName(type_),
                    EnemyAnimationLogName(source.animation),
                    animationTuning.path.c_str(),
                    clip.boneMatch.matchedCount, clip.boneMatch.totalCount,
                    clip.boneMatch.normalizedMatchedCount,
                    clip.boneMatch.normalizedTotalCount,
                    clip.boneMatch.baseFrameCount,
                    clip.boneMatch.animationFrameCount,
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
                    clip.boneMatch.frameScaleRatio,
                    clip.boneMatch.rawSpreadRatioAtStart,
                    clip.boneMatch.rawSpreadRatioAtMiddle,
                    clip.boneMatch.rawFrameScaleRatioAtStart,
                    clip.boneMatch.rawFrameScaleRatioAtMiddle,
                    clip.boneMatch.animationCount,
                    clip.boneMatch.animationTotalTime,
                    clip.boneMatch.poseChangeRate,
                    clip.boneMatch.attachWithNameCheck ? "YES" : "NO",
                    clip.boneMatch.isPoseStatic ? "YES" : "NO",
                    clip.boneMatch.armAngleChangeDegrees,
                    clip.boneMatch.needsArmDrive ? "YES" : "NO",
                    static_cast<int>(
                        clip.boneMatch.armFrameMappings.size()),
                    clip.boneMatch.baseHipsFrameName.c_str(),
                    clip.boneMatch.animationHipsFrameName.c_str());
                if (!clip.boneMatch.unmatchedBaseArmFrames.empty() ||
                    !clip.boneMatch.unmatchedAnimationArmFrames.empty()) {
                    DebugLog::Write(
                        "Enemy: 腕フレーム対応なし type=%s slot=%s "
                        "path=%s base=[%s] animation=[%s]\n",
                        EnemyTypeLogName(type_),
                        EnemyAnimationLogName(source.animation),
                        animationTuning.path.c_str(),
                        clip.boneMatch.unmatchedBaseArmFrames.c_str(),
                        clip.boneMatch
                            .unmatchedAnimationArmFrames.c_str());
                }
                if (clip.boneMatch.isPoseChecked &&
                    !clip.boneMatch.isPoseValid) {
                    DebugLog::Write(
                        "Enemy: 装着後の姿勢が異常なため静止ポーズで"
                        "表示します type=%s slot=%s path=%s "
                        "attachedHips=%.3f,%.3f,%.3f restHips=%.3f,%.3f,%.3f "
                        "attachedSpread=%.4f restSpread=%.4f\n",
                        EnemyTypeLogName(type_),
                        EnemyAnimationLogName(source.animation),
                        animationTuning.path.c_str(),
                        clip.boneMatch.attachedHipsModelPosition.x,
                        clip.boneMatch.attachedHipsModelPosition.y,
                        clip.boneMatch.attachedHipsModelPosition.z,
                        clip.boneMatch.restHipsModelPosition.x,
                        clip.boneMatch.restHipsModelPosition.y,
                        clip.boneMatch.restHipsModelPosition.z,
                        clip.boneMatch.attachedBoneSpread,
                        clip.boneMatch.restBoneSpread);
                } else if (clip.boneMatch.isPoseStatic) {
                    // アタッチしても姿勢が変化しない。無効化はせず、
                    // クリップ自体が静止しているかフレーム名が合って
                    // いないかを、総時間と変化量で追えるようにする。
                    DebugLog::Write(
                        "Enemy: アニメーションを付けても姿勢が変化"
                        "しません type=%s slot=%s path=%s totalTime=%.3f "
                        "poseChange=%.4f nameCheck=%s\n",
                        EnemyTypeLogName(type_),
                        EnemyAnimationLogName(source.animation),
                        animationTuning.path.c_str(),
                        clip.boneMatch.animationTotalTime,
                        clip.boneMatch.poseChangeRate,
                        clip.boneMatch.attachWithNameCheck ? "YES" : "NO");
                } else if (!clip.boneMatch.isUsable) {
                    DebugLog::Write(
                        "Enemy: ボーン名が合っていないため動きません "
                        "path=%s「Mixamoアニメーションを入れる」から"
                        "取り込んでください\n",
                        animationTuning.path.c_str());
                }
            }
        }
        if (!isBoneMatchCached && clip.modelHandle != -1 &&
            baseModelHandle_ != -1 && modelHandle_ != -1) {
            boneMatchCache.emplace(boneMatchKey, clip.boneMatch);
        }
        // 読み込み結果のログは初回（キャッシュ未登録時）だけ残す。
        // 出現のたびに全スロット分を書き出すと、それ自体が固まりに
        // なるためである。失敗も種類×スロットごとに1回だけにする。
        static bool loggedLoadFailure[8][static_cast<size_t>(
            EnemyAnimation::Count)] = {};
        const size_t typeIndex = static_cast<size_t>(type_);
        const size_t slotIndex = static_cast<size_t>(source.animation);
        const bool shouldLogFailure =
            clip.modelHandle == -1 && typeIndex < 8 &&
            !loggedLoadFailure[typeIndex][slotIndex];
        if (shouldLogFailure) {
            loggedLoadFailure[typeIndex][slotIndex] = true;
        }
        if (!animationTuning.path.empty() &&
            ((!isBoneMatchCached && clip.modelHandle != -1) ||
             shouldLogFailure)) {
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
                          float blendSeconds, float playbackSpeedScale,
                          bool isForceRestart)
{
    const float previousSpeedScale = playbackSpeedScale_;
    blendDurationSeconds_ = std::max(0.0f, blendSeconds);
    playbackSpeedScale_ = playbackSpeedScale;
    if (!isForceRestart && animation == currentAnimation_ &&
        (attachedAnimationIndex_ != -1 || hasAttemptedCurrentAnimation_)) {
        // 同じアニメーションを毎フレーム付け直すと再生時刻が戻り、
        // 震えて見える。失敗時も付け直しを繰り返さない。
        isAnimationLooping_ = isLooping;
        return;
    }
    hasAttemptedCurrentAnimation_ = true;
    // 腕の直接駆動はクリップごとに付け替える。前のクリップ分を
    // 残すと、次のクリップでも腕が固定されてしまう。
    if (modelHandle_ != -1) {
        ResetArmFrameDrive(
            modelHandle_,
            animationClips_[static_cast<size_t>(currentAnimation_)]
                .boneMatch);
    }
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
    // 敵は複数いるため、アタッチ可否と理由は種類×スロットごとに
    // 1回だけ記録する。付けなかった場合も理由が1行で分かるように
    // する（usableで弾いたのか、アタッチ自体が失敗したのか）。
    static bool loggedAttachResult[8][static_cast<size_t>(
        EnemyAnimation::Count)] = {};
    const size_t typeIndex = static_cast<size_t>(type_);
    const size_t animationIndex = static_cast<size_t>(animation);
    const bool shouldLogAttach = typeIndex < 8 &&
                                 !loggedAttachResult[typeIndex][animationIndex];
    if (shouldLogAttach) {
        loggedAttachResult[typeIndex][animationIndex] = true;
    }
    if (clip.modelHandle == -1 || modelHandle_ == -1 ||
        !clip.boneMatch.isUsable) {
        if (shouldLogAttach) {
            DebugLog::Write(
                "Enemy: アニメーションアタッチ不可 type=%s slot=%s "
                "path=%s usable=%s poseChecked=%s poseValid=%s "
                "scaleCorrection=%.4f attachedIndex=-1 reason=%s\n",
                EnemyTypeLogName(type_), EnemyAnimationLogName(animation),
                clip.path.c_str(),
                clip.boneMatch.isUsable ? "YES" : "NO",
                clip.boneMatch.isPoseChecked ? "YES" : "NO",
                clip.boneMatch.isPoseValid ? "YES" : "NO",
                clip.boneMatch.animationScaleCorrection,
                clip.modelHandle == -1
                    ? "アニメーションモデル無し"
                    : modelHandle_ == -1 ? "本体モデル無し"
                                         : "ボーン照合・姿勢検証で無効");
        }
        // ボーン名が合わない場合はアタッチせず静止ポーズで表示する。
        return;
    }

    // 名前照合で骨が駆動されないクリップは、読み込み時の検証で
    // フレーム番号順アタッチへ切り替えてある。その方式で付ける。
    attachedAnimationIndex_ = MV1AttachAnim(
        modelHandle_, 0, clip.modelHandle,
        clip.boneMatch.attachWithNameCheck ? TRUE : FALSE);
    if (attachedAnimationIndex_ != -1) {
        attachedAnimationTotalTime_ = MV1GetAttachAnimTotalTime(
            modelHandle_, attachedAnimationIndex_);
        MV1SetAttachAnimTime(modelHandle_, attachedAnimationIndex_, 0.0f);
        MV1SetAttachAnimBlendRate(modelHandle_, attachedAnimationIndex_,
                                  blendRate_);
    }
    if (shouldLogAttach) {
        DebugLog::Write(
            "Enemy: アニメーションアタッチ%s type=%s slot=%s path=%s "
            "usable=%s poseChecked=%s poseValid=%s "
            "scaleCorrection=%.4f attachedIndex=%d nameCheck=%s "
            "totalTime=%.3f poseChange=%.4f\n",
            attachedAnimationIndex_ != -1 ? "成功" : "失敗",
            EnemyTypeLogName(type_), EnemyAnimationLogName(animation),
            clip.path.c_str(), clip.boneMatch.isUsable ? "YES" : "NO",
            clip.boneMatch.isPoseChecked ? "YES" : "NO",
            clip.boneMatch.isPoseValid ? "YES" : "NO",
            clip.boneMatch.animationScaleCorrection,
            attachedAnimationIndex_,
            clip.boneMatch.attachWithNameCheck ? "YES" : "NO",
            attachedAnimationTotalTime_, clip.boneMatch.poseChangeRate);
    }
    if (attachedAnimationIndex_ == -1) {
        // 骨名が合わない場合は別モデルへ差し替えず、本体モデルの
        // 静止ポーズ＋上下動で表示する（VRM取込時など）。
        return;
    }
}

void Enemy::UpdateAnimator(float deltaTime,
                           const AnimatorParameters& parameters)
{
    lastAnimatorParameters_ = parameters;
    const AnimatorDecision decision = animator_.Update(
        deltaTime, parameters, AnimatorTuning());
    previousAnimatorState_ = decision.previousState;
    isRootMotionEnabled_ = decision.isRootMotionEnabled;
    isRootMotionVertical_ = decision.isRootMotionVertical;
    rootMotionScale_ = decision.rootMotionScale;
    if (decision.isStateChanged) {
        EnemyAnimation animation = ToEnemyAnimation(decision.state);
        // 被弾・ダウン・死亡スロットが未設定なら、静止ポーズで固まらず
        // 待機へ戻す（従来の見た目を保つ）。
        const AnimationClip& clip =
            animationClips_[static_cast<size_t>(animation)];
        if ((animation == EnemyAnimation::Hit ||
             animation == EnemyAnimation::Down ||
             animation == EnemyAnimation::Death) &&
            (clip.modelHandle == -1 || !clip.boneMatch.isUsable)) {
            animation = EnemyAnimation::Idle;
        }
        PlayAnimation(animation, decision.isLooping,
                      decision.blendSeconds, decision.playbackSpeed,
                      animation == currentAnimation_);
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
        attackAnimationTimer_ = std::max(
            0.6f, ClipDurationSeconds(EnemyAnimation::Attack));
    } else if (attackAnimationTimer_ > 0.0f) {
        attackAnimationTimer_ =
            std::max(0.0f, attackAnimationTimer_ - deltaTime);
        attackWindupTimer_ =
            std::max(0.0f, attackWindupTimer_ - deltaTime);
    }
    AnimatorParameters evaluated = parameters;
    evaluated.isAttacking = attackAnimationTimer_ > 0.0f;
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
                                  : animation == EnemyAnimation::Hit
                                        ? AnimatorState::Hit
                                        : animation == EnemyAnimation::Down
                                              ? AnimatorState::Down
                                              : animation ==
                                                        EnemyAnimation::Death
                                                    ? AnimatorState::Death
                                                    : AnimatorState::Idle);
        PlayAnimation(animation,
                      animation == EnemyAnimation::Idle ||
                          animation == EnemyAnimation::Move ||
                          animation == EnemyAnimation::Down);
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
    // 攻撃の軌跡の経過時計。描画側で古い点を落とすのに使う。
    attackTrailClockSeconds_ += deltaTime;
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
    // 体は動くのに腕だけTポーズのままのクリップでは、対応表で
    // 腕フレームを直接駆動する（大型Idle等）。
    if (clip.boneMatch.needsArmDrive &&
        attachedAnimationIndex_ != -1 && modelHandle_ != -1) {
        const float easedBlend =
            blendRate_ * blendRate_ * (3.0f - 2.0f * blendRate_);
        ApplyArmFrameDrive(modelHandle_, clip.modelHandle,
                           clip.boneMatch, animationTime_, easedBlend);
    }
    // 腰の移動を正規化し、足が地面から離れないよう補正する。
    {
        const float modelYaw =
            yaw_ + ModelYawOffsetDegrees() * DX_PI_F / 180.0f;
        const bool hasAnimation =
            attachedAnimationIndex_ != -1 && modelHandle_ != -1;
        // 描画と同じ倍率（設定Scale×アニメーション単位補正）を使う。
        const float correctionScale =
            CurrentStats().modelScale * AnimationScaleCorrection();
        const VECTOR targetCorrection =
            hasAnimation
                ? CalculateRootMotionCorrection(
                      modelHandle_, clip.boneMatch, correctionScale,
                      modelYaw,
                      isRootMotionVertical_,
                      ModelPitchOffsetDegrees() * DX_PI_F / 180.0f,
                      ModelRollOffsetDegrees() * DX_PI_F / 180.0f)
                : VGet(0.0f, 0.0f, 0.0f);
        rootMotionCorrection_ = SmoothRootMotionCorrection(
            rootMotionCorrection_, targetCorrection, deltaTime);
        // ルートモーション有効時は腰の移動量の差分を位置へ加算する。
        // 描画側では同じ分を差し引いているため二重に動かない。
        const VECTOR rawDeviation =
            hasAnimation
                ? CalculateRootMotionRawDeviation(
                      modelHandle_, clip.boneMatch, correctionScale,
                      modelYaw,
                      ModelPitchOffsetDegrees() * DX_PI_F / 180.0f,
                      ModelRollOffsetDegrees() * DX_PI_F / 180.0f)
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
        const EnemyTypeTuning& typeTuning = TypeTuning();
        // 種類別に揺れものがあればそれを、無ければ敵共通設定を使う。
        const SpringBonesTuning& springBones =
            typeTuning.springBones.chains.empty()
                ? tuning.springBones
                : typeTuning.springBones;
        const VECTOR forward = VGet(std::sin(yaw_), 0.0f, std::cos(yaw_));
        const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
        VECTOR drawPosition = position_;
        drawPosition = VAdd(drawPosition, VScale(right, typeTuning.offset.x));
        drawPosition.y += typeTuning.offset.y;
        // 描画側と同じ接地補正を入れ、揺れものだけ浮かないようにする。
        drawPosition.y += DeathGroundOffsetY();
        drawPosition.y += DownGroundOffsetY();
        drawPosition = VAdd(drawPosition, VScale(forward, typeTuning.offset.z));
        springBones_.Update(modelHandle_, springBones, deltaTime,
                            drawPosition,
                            yaw_ + ModelYawOffsetDegrees() * DX_PI_F /
                                       180.0f,
                            CurrentStats().modelScale *
                                AnimationScaleCorrection(),
                            VSize(VSub(targetPosition_, position_)),
                            ModelPitchOffsetDegrees() * DX_PI_F / 180.0f,
                            ModelRollOffsetDegrees() * DX_PI_F / 180.0f);
    }
}
