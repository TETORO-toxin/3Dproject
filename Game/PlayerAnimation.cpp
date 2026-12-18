/// @file PlayerAnimation.cpp
/// @brief 下半身・上半身レイヤーのアニメーション再生とブレンド。

#include "Player.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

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


/// @brief 回転補間用のクォータニオン。
struct BlendQuaternion {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

BlendQuaternion NormalizeQuaternion(BlendQuaternion q)
{
    const float length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z +
                                   q.w * q.w);
    if (length <= 0.000001f) {
        return {};
    }
    q.x /= length;
    q.y /= length;
    q.z /= length;
    q.w /= length;
    return q;
}

/// @brief DxLibの行ベクトル規約の回転行列からクォータニオンを取り出す。
BlendQuaternion QuaternionFromMatrix(const MATRIX& matrix)
{
    // 行の長さ（スケール）を除いてから変換する。
    float m[3][3];
    for (int row = 0; row < 3; ++row) {
        const float length = std::sqrt(matrix.m[row][0] * matrix.m[row][0] +
                                       matrix.m[row][1] * matrix.m[row][1] +
                                       matrix.m[row][2] * matrix.m[row][2]);
        const float inverse = length > 0.000001f ? 1.0f / length : 0.0f;
        for (int column = 0; column < 3; ++column) {
            m[row][column] = matrix.m[row][column] * inverse;
        }
    }
    BlendQuaternion q;
    const float trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > 0.0f) {
        const float scale = std::sqrt(trace + 1.0f) * 2.0f;
        q.w = 0.25f * scale;
        q.x = (m[1][2] - m[2][1]) / scale;
        q.y = (m[2][0] - m[0][2]) / scale;
        q.z = (m[0][1] - m[1][0]) / scale;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        const float scale =
            std::sqrt(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
        q.w = (m[1][2] - m[2][1]) / scale;
        q.x = 0.25f * scale;
        q.y = (m[0][1] + m[1][0]) / scale;
        q.z = (m[0][2] + m[2][0]) / scale;
    } else if (m[1][1] > m[2][2]) {
        const float scale =
            std::sqrt(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
        q.w = (m[2][0] - m[0][2]) / scale;
        q.x = (m[0][1] + m[1][0]) / scale;
        q.y = 0.25f * scale;
        q.z = (m[1][2] + m[2][1]) / scale;
    } else {
        const float scale =
            std::sqrt(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
        q.w = (m[0][1] - m[1][0]) / scale;
        q.x = (m[0][2] + m[2][0]) / scale;
        q.y = (m[1][2] + m[2][1]) / scale;
        q.z = 0.25f * scale;
    }
    return NormalizeQuaternion(q);
}

/// @brief クォータニオンを行ベクトル規約の回転行列へ戻す。
MATRIX MatrixFromQuaternion(const BlendQuaternion& q)
{
    MATRIX result = MGetIdent();
    const float xx = q.x * q.x;
    const float yy = q.y * q.y;
    const float zz = q.z * q.z;
    const float xy = q.x * q.y;
    const float xz = q.x * q.z;
    const float yz = q.y * q.z;
    const float wx = q.w * q.x;
    const float wy = q.w * q.y;
    const float wz = q.w * q.z;
    result.m[0][0] = 1.0f - 2.0f * (yy + zz);
    result.m[0][1] = 2.0f * (xy + wz);
    result.m[0][2] = 2.0f * (xz - wy);
    result.m[1][0] = 2.0f * (xy - wz);
    result.m[1][1] = 1.0f - 2.0f * (xx + zz);
    result.m[1][2] = 2.0f * (yz + wx);
    result.m[2][0] = 2.0f * (xz + wy);
    result.m[2][1] = 2.0f * (yz - wx);
    result.m[2][2] = 1.0f - 2.0f * (xx + yy);
    return result;
}

/// @brief 2つの回転を最短経路で補間する。
BlendQuaternion SlerpQuaternion(BlendQuaternion a, BlendQuaternion b,
                                float rate)
{
    a = NormalizeQuaternion(a);
    b = NormalizeQuaternion(b);
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0.0f) {
        // 同じ回転の裏表現へ寄せ、遠回りの補間を避ける。
        b.x = -b.x;
        b.y = -b.y;
        b.z = -b.z;
        b.w = -b.w;
        dot = -dot;
    }
    const float t = std::clamp(rate, 0.0f, 1.0f);
    if (dot > 0.9995f) {
        return NormalizeQuaternion(
            {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
             a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t});
    }
    const float angle = std::acos(std::clamp(dot, -1.0f, 1.0f));
    const float sine = std::sin(angle);
    const float weightA = std::sin((1.0f - t) * angle) / sine;
    const float weightB = std::sin(t * angle) / sine;
    return NormalizeQuaternion(
        {a.x * weightA + b.x * weightB, a.y * weightA + b.y * weightB,
         a.z * weightA + b.z * weightB, a.w * weightA + b.w * weightB});
}

/// @brief ローカル行列同士を、回転は球面補間・位置と倍率は線形補間で混ぜる。
MATRIX BlendLocalMatrix(const MATRIX& from, const MATRIX& to, float rate)
{
    const float t = std::clamp(rate, 0.0f, 1.0f);
    MATRIX result = MatrixFromQuaternion(SlerpQuaternion(
        QuaternionFromMatrix(from), QuaternionFromMatrix(to), t));
    // 元の行の長さ（ボーンのスケール）を保つ。
    for (int row = 0; row < 3; ++row) {
        const float fromLength =
            std::sqrt(from.m[row][0] * from.m[row][0] +
                      from.m[row][1] * from.m[row][1] +
                      from.m[row][2] * from.m[row][2]);
        const float toLength = std::sqrt(to.m[row][0] * to.m[row][0] +
                                         to.m[row][1] * to.m[row][1] +
                                         to.m[row][2] * to.m[row][2]);
        const float length = fromLength + (toLength - fromLength) * t;
        for (int column = 0; column < 3; ++column) {
            result.m[row][column] *= length;
        }
    }
    for (int column = 0; column < 3; ++column) {
        result.m[3][column] =
            from.m[3][column] + (to.m[3][column] - from.m[3][column]) * t;
    }
    return result;
}

/// @brief フレーム名から上半身マスクの重みを決める。対象外は0。
/// @details 胸から上へ滑らかに強くし、肩で境目を作らない。
/// 左右の腕は同じ重みにし、片腕だけ引かれる状態を避ける。
float UpperMaskWeightForName(const char* frameName)
{
    if (frameName == nullptr) {
        return 0.0f;
    }
    std::string name(frameName);
    for (char& character : name) {
        character = static_cast<char>(
            std::tolower(static_cast<unsigned char>(character)));
    }
    const auto contains = [&name](const char* keyword) {
        return name.find(keyword) != std::string::npos;
    };
    // 脚・腰は下半身側のまま。名前の部分一致で誤って拾わない。
    if (contains("hips") || contains("pelvis") || contains("upleg") ||
        contains("leg") || contains("foot") || contains("toe") ||
        contains("腰") || contains("足")) {
        return 0.0f;
    }
    // 胸・背骨の重みが弱いと構えクリップの胸の向きが移動側へ
    // 引かれ、腕だけが正面から外れる。境目は背骨で作り、胸から
    // 上はほぼ構えポーズそのままにする。
    if (contains("upperchest") || contains("chest") || contains("胸")) {
        return 0.92f;
    }
    if (contains("spine") || contains("背骨")) {
        return 0.55f;
    }
    if (contains("neck") || contains("首")) {
        return 0.9f;
    }
    if (contains("head") || contains("頭")) {
        return 0.9f;
    }
    if (contains("shoulder") || contains("clavicle") || contains("肩")) {
        return 1.0f;
    }
    if (contains("arm") || contains("forearm") || contains("elbow") ||
        contains("hand") || contains("wrist") || contains("finger") ||
        contains("thumb") || contains("index") || contains("middle") ||
        contains("ring") || contains("pinky") || contains("腕") ||
        contains("肘") || contains("手") || contains("指")) {
        return 1.0f;
    }
    return 0.0f;
}

/// @brief 照準方向への上半身補正を背骨と胸で分担する割合。
/// @details 親子で重なるため、合計が1になるよう分ける。
float UpperTwistShareForName(const char* frameName)
{
    if (frameName == nullptr) {
        return 0.0f;
    }
    std::string name(frameName);
    for (char& character : name) {
        character = static_cast<char>(
            std::tolower(static_cast<unsigned char>(character)));
    }
    if (name.find("upperchest") != std::string::npos ||
        name.find("chest") != std::string::npos ||
        name.find("胸") != std::string::npos) {
        return 0.6f;
    }
    if (name.find("spine") != std::string::npos ||
        name.find("背骨") != std::string::npos) {
        return 0.4f;
    }
    return 0.0f;
}

/// @brief フレーム名を小文字化してキーワードを含むか調べる。
bool FrameNameContains(const char* frameName, const char* keyword)
{
    if (frameName == nullptr) {
        return false;
    }
    std::string name(frameName);
    for (char& character : name) {
        character = static_cast<char>(
            std::tolower(static_cast<unsigned char>(character)));
    }
    return name.find(keyword) != std::string::npos;
}

/// @brief 肩・鎖骨のフレームか。共通アームスペースの付け根になる。
bool IsShoulderFrameName(const char* frameName)
{
    return FrameNameContains(frameName, "shoulder") ||
           FrameNameContains(frameName, "clavicle") ||
           FrameNameContains(frameName, "肩") ||
           FrameNameContains(frameName, "鎖骨");
}

/// @brief 上腕のフレームか。肩が無いリグではこちらが付け根になる。
bool IsUpperArmFrameName(const char* frameName)
{
    return FrameNameContains(frameName, "upperarm") ||
           FrameNameContains(frameName, "上腕");
}

/// @brief 角度差を -π〜π へ丸める。
float WrapAngle(float angle)
{
    while (angle > DX_PI_F) {
        angle -= DX_PI_F * 2.0f;
    }
    while (angle < -DX_PI_F) {
        angle += DX_PI_F * 2.0f;
    }
    return angle;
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
    const bool isUpperTarget =
        toState == AnimatorState::Aim || toState == AnimatorState::Shoot ||
        toState == AnimatorState::CoinThrow ||
        toState == AnimatorState::Reload;
    if (isUpperTarget) {
        // 構え・射撃などは本編と同じ上半身マスクで確認する。
        // 全身で混ぜて見ると、本編の腕の向きと食い違ってしまう。
        if (lowerAnimation_.currentAnimation != fromAnimation ||
            lowerAnimation_.hasPreviousAnimation) {
            PlayAnimation(fromAnimation, true, AnimationLayer::Full, 0.0f);
        }
        if (upperAnimation_.currentAnimation != toAnimation ||
            !upperAnimation_.hasCurrentAnimation) {
            PlayAnimation(toAnimation, true, AnimationLayer::Upper, 0.0f);
        }
        lowerAnimation_.isBlendRateManual = false;
        lowerAnimation_.blendRate = 1.0f;
        isUpperPreviewManual_ = true;
        upperPreviewWeight_ = std::clamp(blendRate, 0.0f, 1.0f);
        previousAnimatorState_ = fromState;
        return;
    }
    isUpperPreviewManual_ = false;
    ClearUpperAnimation();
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
    isUpperPreviewManual_ = false;
    ClearUpperAnimation();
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
    // 上半身は複製モデルで評価し、後で胸から上のボーンだけを写す。
    // 複製が作れなかった場合だけ、従来どおり本体へ直接付ける。
    const int targetModelHandle =
        isUpperLayer && upperPoseModelHandle_ != -1
            ? upperPoseModelHandle_
            : baseModelHandle_;
    if (isUpperLayer) {
        upperWeightTarget_ = 1.0f;
        // 射撃のような短い遷移でも、入りで跳ねない最低限の時間を取る。
        upperFadeSeconds_ =
            std::clamp(blendSeconds, 0.08f, 0.35f);
    }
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
            targetModelHandle != -1) {
            MV1DetachAnim(targetModelHandle,
                          layerState.currentAttachIndex);
        }
        if (isUpperLayer) {
            upperWeightTarget_ = 0.0f;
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
        MV1DetachAnim(targetModelHandle, layerState.previousAttachIndex);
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
        MV1AttachAnim(targetModelHandle, 0, clip.modelHandle, FALSE);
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
            ? MV1GetAttachAnimTotalTime(targetModelHandle, layerState.currentAttachIndex)
            : 0.0f;
    layerState.blendRate =
        layerState.previousAttachIndex == -1 ||
                layerState.blendDurationSeconds <= 0.0f
            ? 1.0f
            : 0.0f;
}

void Player::ReleaseAimForWipeout()
{
    // 構え状態を解除する。演出中は世界がスローモーションで進むため、
    // 通常のフェードに任せると構えが長く残ってしまう。
    isAimDirectionFrozen_ = true;
    isAimHeld_ = false;
    wasAimHeld_ = false;
    aimBlend_ = 0.0f;
    // 上半身ポーズは決めポーズとして残すが、照準方向へのねじり補正は
    // ApplyUpperBodyMask 側で止めるため、演出カメラを追わない。
}

void Player::EndWipeoutPose()
{
    isAimDirectionFrozen_ = false;
    isAimHeld_ = false;
    wasAimHeld_ = false;
    aimBlend_ = 0.0f;
    // 残した上半身ポーズは通常のフェードで戻す。
    upperWeightTarget_ = 0.0f;
}

void Player::ClearUpperAnimation()
{
    const int targetModelHandle = upperPoseModelHandle_ != -1
                                      ? upperPoseModelHandle_
                                      : baseModelHandle_;
    if (targetModelHandle != -1) {
        if (upperAnimation_.currentAttachIndex != -1) {
            MV1DetachAnim(targetModelHandle,
                          upperAnimation_.currentAttachIndex);
        }
        if (upperAnimation_.previousAttachIndex != -1) {
            MV1DetachAnim(targetModelHandle,
                          upperAnimation_.previousAttachIndex);
        }
    }
    upperAnimation_ = AnimationLayerState{};
    upperWeight_ = 0.0f;
    upperWeightTarget_ = 0.0f;
    ResetUpperBodyMask();
}

void Player::ResetUpperBodyMask()
{
    if (!isUpperMaskApplied_ || baseModelHandle_ == -1) {
        isUpperMaskApplied_ = false;
        return;
    }
    for (const UpperMaskFrame& frame : upperMaskFrames_) {
        MV1ResetFrameUserLocalMatrix(baseModelHandle_, frame.frameIndex);
    }
    isUpperMaskApplied_ = false;
}

void Player::ApplyUpperBodyMask()
{
    if (baseModelHandle_ == -1 || upperPoseModelHandle_ == -1 ||
        upperWeight_ <= 0.001f ||
        !upperAnimation_.hasCurrentAnimation) {
        ResetUpperBodyMask();
        return;
    }
    if (!isUpperMaskBuilt_) {
        isUpperMaskBuilt_ = true;
        const int frameCount = MV1GetFrameNum(baseModelHandle_);
        // 共通アームスペースは両腕の付け根へ効かせる。肩がある
        // リグでは肩、無いリグでは上腕を付け根にする。両方へ
        // 効かせると二重にずれるため、どちらか一方だけ選ぶ。
        bool hasShoulderFrame = false;
        for (int frameIndex = 0; frameIndex < frameCount; ++frameIndex) {
            if (IsShoulderFrameName(
                    MV1GetFrameName(baseModelHandle_, frameIndex))) {
                hasShoulderFrame = true;
                break;
            }
        }
        for (int frameIndex = 0; frameIndex < frameCount; ++frameIndex) {
            const char* frameName =
                MV1GetFrameName(baseModelHandle_, frameIndex);
            const float weight = UpperMaskWeightForName(frameName);
            if (weight > 0.0f) {
                const float twistShare = UpperTwistShareForName(frameName);
                const bool isArmRoot =
                    hasShoulderFrame ? IsShoulderFrameName(frameName)
                                     : IsUpperArmFrameName(frameName);
                upperMaskFrames_.push_back(
                    {frameIndex, weight, twistShare, isArmRoot});
            }
        }
        DebugLog::Write(
            "Player: 上半身マスク対象フレーム数=%d\n",
            static_cast<int>(upperMaskFrames_.size()));
    }
    if (upperMaskFrames_.empty()) {
        return;
    }
    // 前フレームの上書きを外してから本体側の姿勢を読む。
    // 上書きしたまま読むと、自分の結果を混ぜ続けてしまう。
    ResetUpperBodyMask();
    const float easedWeight = EaseBlendRate(upperWeight_);
    // 上半身を照準方向へ向ける補正。モデル全体の向き（currentYaw_）は
    // 移動や旋回の遅れで照準からずれるため、その差を背骨と胸へ分けて
    // ねじる。上下も照準の仰角へ割合分だけ追従させる。
    const PlayerTuning& playerTuning = tuningConfig_->GetValues().player;
    // 腕の向き補正は構え用と射撃用を別々に持ち、射撃モーション中は
    // 射撃用へ滑らかに寄せる。構えで合わせた数値が射撃でもそのまま
    // 効いてずれる、という状態を避けるための分離。
    const float shootRate = EaseBlendRate(shootArmWeight_);
    const float yawOffsetDegrees =
        playerTuning.aimUpperYawOffsetDegrees +
        (playerTuning.shootUpperYawOffsetDegrees -
         playerTuning.aimUpperYawOffsetDegrees) * shootRate;
    const float pitchOffsetDegrees =
        playerTuning.aimUpperPitchOffsetDegrees +
        (playerTuning.shootUpperPitchOffsetDegrees -
         playerTuning.aimUpperPitchOffsetDegrees) * shootRate;
    float aimYawCorrection = yawOffsetDegrees * DX_PI_F / 180.0f;
    float aimPitchCorrection = pitchOffsetDegrees * DX_PI_F / 180.0f;
    // WIPEOUT演出中は演出カメラの向きへ上半身をねじらない。
    // カットの切り替えでカメラが跳んでも、腕と胸は決めポーズのまま。
    if (camera_ != nullptr && !isAimDirectionFrozen_) {
        const VECTOR cameraForward = camera_->GetForwardXZ();
        const float cameraYaw =
            std::atan2(cameraForward.x, cameraForward.z);
        const float twistLimit =
            std::clamp(playerTuning.aimUpperTwistLimitDegrees, 0.0f, 90.0f) *
            DX_PI_F / 180.0f;
        aimYawCorrection += std::clamp(WrapAngle(cameraYaw - currentYaw_),
                                       -twistLimit, twistLimit);
        const VECTOR aimDirection = camera_->GetAimDirection();
        const float aimLength = VSize(aimDirection);
        if (aimLength > 0.0001f) {
            const float aimPitch = std::asin(std::clamp(
                aimDirection.y / aimLength, -1.0f, 1.0f));
            // 上下補正は照準追従へ加算する。代入すると補正値が
            // 消えてしまい、上下だけ調整が効かなくなる。
            aimPitchCorrection += aimPitch *
                std::clamp(playerTuning.aimUpperPitchScale, 0.0f, 1.0f);
        }
    }
    for (const UpperMaskFrame& frame : upperMaskFrames_) {
        const MATRIX baseLocal =
            MV1GetFrameLocalMatrix(baseModelHandle_, frame.frameIndex);
        const MATRIX upperLocal =
            MV1GetFrameLocalMatrix(upperPoseModelHandle_, frame.frameIndex);
        MATRIX blended = BlendLocalMatrix(baseLocal, upperLocal,
                                          easedWeight * frame.weight);
        if (frame.twistShare > 0.0f) {
            const float share = easedWeight * frame.twistShare;
            // 親空間で回すため、補正行列を左から掛ける。
            const MATRIX correction = MMult(
                MGetRotX(aimPitchCorrection * share),
                MGetRotY(aimYawCorrection * share));
            blended = MMult(correction, blended);
        }
        if (frame.isArmRoot) {
            // 共通アームスペース。構え・射撃のどちらでも両腕の
            // 付け根を同じだけずらし、銃モデルが収まる空間を
            // まとめて調整する。手に付く銃も一緒に動く。
            // 上半身の重みで薄めるため、構えの入り・抜けで跳ねない。
            const float degreesToRadians = DX_PI_F / 180.0f;
            const MATRIX armSpaceRotation = MMult(
                MMult(MGetRotZ(playerTuning.armSpaceRollOffsetDegrees *
                               degreesToRadians * easedWeight),
                      MGetRotX(playerTuning.armSpacePitchOffsetDegrees *
                               degreesToRadians * easedWeight)),
                MGetRotY(playerTuning.armSpaceYawOffsetDegrees *
                         degreesToRadians * easedWeight));
            blended = MMult(armSpaceRotation, blended);
            // 位置ずれはメートル指定。ボーンのローカル単位へは
            // モデル倍率で割り戻して換算する。
            const float localScale =
                easedWeight / std::max(0.001f, playerTuning.scale);
            blended.m[3][0] += playerTuning.armSpaceOffset.x * localScale;
            blended.m[3][1] += playerTuning.armSpaceOffset.y * localScale;
            blended.m[3][2] += playerTuning.armSpaceOffset.z * localScale;
        }
        MV1SetFrameUserLocalMatrix(baseModelHandle_, frame.frameIndex,
                                   blended);
    }
    isUpperMaskApplied_ = true;
}

void Player::UpdateAnimation(float deltaTime)
{
    // 構えを離したら、上半身を即座に外さずフェードで戻す。
    if (upperAnimation_.hasCurrentAnimation &&
        upperAnimation_.currentAnimation == PlayerAnimation::Aim &&
        !isAimHeld_ && !isUpperPreviewManual_) {
        upperWeightTarget_ = 0.0f;
    }
    UpdateAnimationLayer(lowerAnimation_, deltaTime, false);
    UpdateAnimationLayer(upperAnimation_, deltaTime, true);
    if (isUpperPreviewManual_) {
        upperWeight_ = upperPreviewWeight_;
    } else if (upperWeight_ != upperWeightTarget_) {
        const float step = deltaTime / std::max(0.01f, upperFadeSeconds_);
        upperWeight_ = upperWeight_ < upperWeightTarget_
                           ? std::min(upperWeightTarget_, upperWeight_ + step)
                           : std::max(upperWeightTarget_, upperWeight_ - step);
    }
    if (upperWeightTarget_ <= 0.0f && upperWeight_ <= 0.001f &&
        upperAnimation_.hasCurrentAnimation && !isUpperPreviewManual_) {
        ClearUpperAnimation();
    }
    // 射撃用腕補正への移行割合を平滑化する。射撃クリップが無い
    // 場合は構えポーズへフォールバックするため、射撃タイマーでも
    // 射撃中として扱う。WIPEOUT中は決めポーズを保つため凍結する。
    if (!isAimDirectionFrozen_) {
        const bool isShooting =
            (upperAnimation_.hasCurrentAnimation &&
             upperAnimation_.currentAnimation == PlayerAnimation::Shoot) ||
            shootActionTimer_ > 0.0f;
        float shootTarget = isShooting ? 1.0f : 0.0f;
        if (isUpperPreviewManual_) {
            // ブレンド確認で射撃を選んだら、射撃用の数値で確認できる
            // よう即座に射撃側へ寄せる。
            shootTarget =
                upperAnimation_.currentAnimation == PlayerAnimation::Shoot
                    ? 1.0f
                    : 0.0f;
            shootArmWeight_ = shootTarget;
        } else {
            const float step = deltaTime / 0.12f;
            shootArmWeight_ =
                shootArmWeight_ < shootTarget
                    ? std::min(shootTarget, shootArmWeight_ + step)
                    : std::max(shootTarget, shootArmWeight_ - step);
        }
    }
    ApplyUpperBodyMask();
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

    const int targetModelHandle =
        isUpperLayer && upperPoseModelHandle_ != -1
            ? upperPoseModelHandle_
            : baseModelHandle_;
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
        MV1SetAttachAnimTime(targetModelHandle, layerState.currentAttachIndex,
                             ratio * layerState.currentTotalTime);
        MV1SetAttachAnimBlendRate(targetModelHandle, layerState.currentAttachIndex,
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
            MV1SetAttachAnimTime(targetModelHandle, layerState.previousAttachIndex,
                                 ratio * layerState.previousTotalTime);
            MV1SetAttachAnimBlendRate(
                targetModelHandle, layerState.previousAttachIndex,
                1.0f - EaseBlendRate(layerState.blendRate));
        }
        if (layerState.blendRate >= 1.0f &&
            !layerState.isBlendRateManual) {
            MV1DetachAnim(targetModelHandle, layerState.previousAttachIndex);
            layerState.previousAttachIndex = -1;
            layerState.hasPreviousAnimation = false;
        }
    }

    // 上半身の非ループ動作が終わったときの扱い。
    // 構え続けている間は構えポーズを保持し、射撃・リロードの後は
    // 構えへ滑らかに戻す。構えていないときはフェードで抜く。
    // 以前はここで即座に外していたため、腕が跳ねて見えた。
    if (isUpperLayer && !layerState.isCurrentLooping &&
        layerState.currentTimeSeconds + 0.001f >= clip.durationSeconds) {
        if (isUpperPreviewManual_) {
            layerState.currentTimeSeconds = 0.0f;
        } else if (isAimHeld_) {
            if (layerState.currentAnimation == PlayerAnimation::Aim) {
                // 構えクリップは短いため、保持中は頭から繰り返す。
                // 重みは落とさないので境目で腕は跳ねない。
                layerState.currentTimeSeconds = 0.0f;
            } else {
                PlayAnimation(PlayerAnimation::Aim, true,
                              AnimationLayer::Upper, 0.12f);
            }
        } else {
            upperWeightTarget_ = 0.0f;
        }
    }
}
