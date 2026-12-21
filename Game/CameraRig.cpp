/// @file CameraRig.cpp
/// @brief カメラの追従、ロックオン追跡、地面回避の実装。

#include "CameraRig.h"

#include <algorithm>
#include <cmath>

#include "../Sys/Input.h"
#include "../Sys/TuningConfig.h"
#include "Arena.h"

namespace {

// 臨界減衰付近に置き、遅れと行き過ぎの両方を抑える。
// 臨界減衰（2*sqrt(剛性)）付近。硬すぎると回転時の目標位置の
// 跳びをそのまま速度へ変えて跳ねるため、少し柔らかく置く。
constexpr float kSpringStiffness = 95.0f;
constexpr float kSpringDamping = 20.0f;
constexpr float kLockOnSpringStiffness = 120.0f;
constexpr float kLockOnSpringDamping = 22.0f;
/// @brief 度をラジアンへ変換する。
float DegreesToRadians(float degrees)
{
    return degrees * DX_PI_F / 180.0f;
}
constexpr float kMinimumHeightAbovePlayer = 1.55f;

/// @brief レイとカプセル軸の最接近から、カメラが入れる距離を求める。
/// @return 当たる場合は手前の距離、当たらなければ-1。
float RaycastCapsuleDistance(const VECTOR& origin, const VECTOR& direction,
                             float maxDistance, const VECTOR& bottom,
                             const VECTOR& top, float radius)
{
    // レイ区間とカプセル軸区間の最接近パラメータを求める。
    const VECTOR axis = VSub(top, bottom);
    const VECTOR between = VSub(origin, bottom);
    const float axisLengthSq = VDot(axis, axis);
    const float directionAxis = VDot(direction, axis);
    const float directionBetween = VDot(direction, between);
    const float axisBetween = VDot(axis, between);
    const float denominator = axisLengthSq - directionAxis * directionAxis;
    float rayRate = 0.0f;
    float axisRate = 0.0f;
    if (denominator > 0.000001f) {
        rayRate = (directionAxis * axisBetween -
                   axisLengthSq * directionBetween) /
                  denominator;
        axisRate = (directionAxis * rayRate + axisBetween) /
                   std::max(0.000001f, axisLengthSq);
    }
    axisRate = std::clamp(axisRate, 0.0f, 1.0f);
    rayRate = directionAxis * axisRate - directionBetween;
    rayRate = std::clamp(rayRate, 0.0f, maxDistance);
    axisRate = axisLengthSq > 0.000001f
                   ? std::clamp((directionAxis * rayRate + axisBetween) /
                                    axisLengthSq,
                                0.0f, 1.0f)
                   : 0.0f;
    const VECTOR rayPoint = VAdd(origin, VScale(direction, rayRate));
    const VECTOR axisPoint = VAdd(bottom, VScale(axis, axisRate));
    const float closestDistance = VSize(VSub(rayPoint, axisPoint));
    const float keepOut = radius + 0.30f;
    if (closestDistance >= keepOut) {
        return -1.0f;
    }
    // 起点（プレイヤー側ピボット）が既にカプセルの内側にある敵は対象外。
    // 囲まれた状態でこれを拾うと寄せ距離が0付近まで潰れ、敵が動くたびに
    // 目標位置が跳ねてカメラが暴走する。避けようがない相手は無視し、
    // 手前の敵と壁だけで寄せを決める。
    {
        const float originAxisRate =
            axisLengthSq > 0.000001f
                ? std::clamp(axisBetween / axisLengthSq, 0.0f, 1.0f)
                : 0.0f;
        const VECTOR originAxisPoint =
            VAdd(bottom, VScale(axis, originAxisRate));
        if (VSize(VSub(origin, originAxisPoint)) < keepOut) {
            return -1.0f;
        }
    }
    // 最接近点より手前でカプセルの膨らみへ入る分だけ戻す。
    const float backOff = std::sqrt(std::max(
        0.0f, keepOut * keepOut - closestDistance * closestDistance));
    return std::max(0.0f, rayRate - backOff);
}

/// @brief 最も手前の衝突。壁か敵かで寄せ方の強さを変えるため区別する。
struct ObstacleHit {
    float distance = -1.0f; ///< 衝突距離。無ければ-1。
    bool isEnemy = false;   ///< 敵カプセルによる衝突か。
};

/// @brief 壁と敵カプセルのうち、最も手前の衝突を返す。
/// @details 敵は最も手前の1体だけが効く。複数敵に囲まれても寄せ先が
///          毎フレーム切り替わらないよう、壁と敵で下限と速度を分ける。
ObstacleHit NearestObstacle(
    const VECTOR& origin, const VECTOR& direction, float maxDistance,
    const std::vector<CameraObstacleCapsule>& capsules)
{
    ObstacleHit nearest;
    nearest.distance =
        Arena::RaycastDistance(origin, direction, maxDistance);
    for (const CameraObstacleCapsule& capsule : capsules) {
        const float hit = RaycastCapsuleDistance(
            origin, direction, maxDistance, capsule.bottom, capsule.top,
            capsule.radius);
        if (hit >= 0.0f &&
            (nearest.distance < 0.0f || hit < nearest.distance)) {
            nearest.distance = hit;
            nearest.isEnemy = true;
        }
    }
    return nearest;
}

/// @brief 衝突からカメラが入れる距離を求める。
/// @details 敵相手では下限を高く保ち、囲まれてもカメラがプレイヤーへ
///          潰れて跳ね回らないようにする。壁は従来どおり手前まで寄せる。
float AllowedDistance(const ObstacleHit& hit, float desiredDistance)
{
    if (hit.distance < 0.0f || !std::isfinite(hit.distance)) {
        return desiredDistance;
    }
    // 壁がピボットのすぐ後ろにある場合に下限で押し切ると、カメラが
    // 壁の内側へ入って真っ暗になる。近すぎる場合はピボット付近まで
    // 寄せ、プレイヤーの近接フェードと高さ方向の逃がしで視界を守る。
    constexpr float kObstacleClearance = 0.32f;
    return std::clamp(hit.distance - kObstacleClearance, 0.02f,
                      std::max(0.02f, desiredDistance));
}

bool IsFiniteVector(const VECTOR& value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) &&
           std::isfinite(value.z);
}

VECTOR FiniteVectorOr(const VECTOR& value, const VECTOR& fallback)
{
    return IsFiniteVector(value) ? value : fallback;
}

/// @brief 点とカプセル軸の距離と、軸上の最接近点を求める。
float PointCapsuleDistance(const VECTOR& point, const VECTOR& bottom,
                           const VECTOR& top, VECTOR* closestPoint)
{
    const VECTOR axis = VSub(top, bottom);
    const float axisLengthSq = VDot(axis, axis);
    const float rate = axisLengthSq > 0.000001f
                           ? std::clamp(VDot(VSub(point, bottom), axis) /
                                            axisLengthSq,
                                        0.0f, 1.0f)
                           : 0.0f;
    const VECTOR closest = VAdd(bottom, VScale(axis, rate));
    if (closestPoint != nullptr) {
        *closestPoint = closest;
    }
    return VSize(VSub(point, closest));
}

/// @brief カプセルの内側へ入ったカメラを外へ押し出す。
/// @return 押し出しを行った場合はtrue。
bool PushOutOfCapsule(VECTOR& position, VECTOR& velocity,
                      const VECTOR& bottom, const VECTOR& top,
                      float radius, float clearance)
{
    VECTOR closest;
    const float distance =
        PointCapsuleDistance(position, bottom, top, &closest);
    const float keepOut = std::max(0.05f, radius) + clearance;
    if (!std::isfinite(distance) || distance >= keepOut) {
        return false;
    }
    VECTOR outward = VSub(position, closest);
    const float outwardLength = VSize(outward);
    if (outwardLength > 0.0001f) {
        outward = VScale(outward, 1.0f / outwardLength);
        position = VAdd(closest, VScale(outward, keepOut));
    } else {
        // 軸上に重なった場合は横方向を決められないため、頭上へ逃がす。
        position = VAdd(top, VGet(0.0f, keepOut, 0.0f));
        outward = VGet(0.0f, 1.0f, 0.0f);
    }
    const float velocityIntoCapsule = VDot(velocity, outward);
    if (velocityIntoCapsule < 0.0f) {
        velocity = VSub(velocity, VScale(outward, velocityIntoCapsule));
    }
    return true;
}
} // namespace

void CameraRig::ResetForBattle()
{
    // 敵のいる+Z方向を向く。オービットの中心はプレイヤーの後方に置かれるため、
    // yaw=πでカメラは-Z側に来る。
    yaw_ = DX_PI_F;
    pitch_ = 0.12f;
    position_ = VGet(0.0f, 3.4f, -25.5f);
    velocity_ = VGet(0.0f, 0.0f, 0.0f);
    targetPosition_ = VGet(0.0f, 1.35f, -16.0f);
    lastForwardXZ_ = VGet(0.0f, 0.0f, 1.0f);
    hasMouseCenter_ = false;
    wasTrackingTarget_ = false;
    fieldOfView_ = DegreesToRadians(
        tuningConfig_ != nullptr
            ? tuningConfig_->GetValues().camera.normalFieldOfViewDegrees
            : CameraTuning{}.normalFieldOfViewDegrees);
    shakeTimer_ = 0.0f;
    shakeDuration_ = 0.0f;
    shakeAmount_ = 0.0f;
    drawTargetPosition_ = targetPosition_;
    fovPunch_ = 0.0f;
    fovPunchVelocity_ = 0.0f;
    recoilOffset_ = 0.0f;
    recoilVelocity_ = 0.0f;
    collisionLimit_ = -1.0f;
    hasCollisionDirection_ = false;
    collisionHoldTimer_ = 0.0f;
    hasSmoothedDesiredFloor_ = false;
    escapePersistFrames_ = 0;
    lockOnSideSign_ = 1.0f;
    lockOnSideOffset_ = 0.0f;
    hasLockOnSideOffset_ = false;
    hasSmoothedAim_ = false;
    smoothedCoinZoomRate_ = 0.0f;
}

VECTOR CameraRig::GetAimDirection() const
{
    const VECTOR forward = VSub(targetPosition_, position_);
    const float length = VSize(forward);
    return length > 0.000001f ? VScale(forward, 1.0f / length)
                              : VGet(0.0f, 0.0f, 1.0f);
}

void CameraRig::AddShake(float amount, float durationSeconds)
{
    // 強い揺れを優先し、連射で揺れが際限なく積み上がらないようにする。
    // 弱い揺れは強い揺れの最中には割り込ませない（位相が跳んで見えるため）。
    if (amount < shakeAmount_ && shakeTimer_ > 0.0f) {
        return;
    }
    const float duration = std::clamp(durationSeconds, 0.05f, 0.45f);
    shakeAmount_ = amount;
    shakeDuration_ = duration;
    shakeTimer_ = duration;
    // 命中ごとに位相をずらし、毎回同じ方向へ跳ねる単調さを避ける。
    shakePhaseSeed_ += 2.399963f;
}

void CameraRig::AddFovPunch(float amount)
{
    // 速度へ足してばねで戻す。直接画角を跳ばすと一瞬で戻って見えない。
    fovPunchVelocity_ += std::clamp(amount, -0.08f, 0.08f) * 22.0f;
}

void CameraRig::AddRecoil(float amount)
{
    recoilVelocity_ -= std::max(0.0f, amount) * 14.0f;
}

void CameraRig::Update(const VECTOR& playerPositionInput,
                       const VECTOR& targetPositionInput,
                       bool isTrackingTarget,
                       const InputState& input,
                       float deltaTime,
                       const AimCameraFrame& aimFrameInput)
{
    // 異常値が一度入るとばねと衝突判定の両方が復帰できなくなるため、
    // 入口で有限値へ戻す。プレイヤー位置自体が壊れている場合は原点基準。
    const VECTOR playerPosition = FiniteVectorOr(
        playerPositionInput, VGet(0.0f, 0.0f, 0.0f));
    const VECTOR targetPosition = FiniteVectorOr(
        targetPositionInput,
        VAdd(playerPosition, VGet(0.0f, 1.35f, 1.0f)));
    AimCameraFrame aimFrame = aimFrameInput;
    aimFrame.blend = std::isfinite(aimFrame.blend) ? aimFrame.blend : 0.0f;
    aimFrame.anchor = FiniteVectorOr(
        aimFrame.anchor, VAdd(playerPosition, VGet(0.0f, 1.45f, 0.0f)));
    aimFrame.sideOffset = std::isfinite(aimFrame.sideOffset)
                              ? std::clamp(aimFrame.sideOffset, -2.0f, 2.0f)
                              : 0.85f;
    aimFrame.coinZoomRate = std::isfinite(aimFrame.coinZoomRate)
                                ? aimFrame.coinZoomRate
                                : 0.0f;
    if (!IsFiniteVector(position_) ||
        VSize(VSub(position_, playerPosition)) > 60.0f) {
        position_ = VAdd(playerPosition, VGet(0.0f, 3.4f, -9.5f));
        velocity_ = VGet(0.0f, 0.0f, 0.0f);
        collisionLimit_ = -1.0f;
        hasCollisionDirection_ = false;
        collisionHoldTimer_ = 0.0f;
        hasSmoothedDesiredFloor_ = false;
        escapePersistFrames_ = 0;
    }
    velocity_ = FiniteVectorOr(velocity_, VGet(0.0f, 0.0f, 0.0f));
    targetPosition_ = FiniteVectorOr(
        targetPosition_, VAdd(playerPosition, VGet(0.0f, 1.35f, 0.0f)));
    drawPosition_ = FiniteVectorOr(drawPosition_, position_);
    if (!std::isfinite(yaw_)) {
        yaw_ = DX_PI_F;
    }
    if (!std::isfinite(pitch_)) {
        pitch_ = 0.12f;
    }
    if (!std::isfinite(fieldOfView_) || fieldOfView_ < 0.2f ||
        fieldOfView_ > 2.4f) {
        fieldOfView_ = 1.08f;
    }
    if (!std::isfinite(collisionLimit_)) {
        collisionLimit_ = -1.0f;
        hasCollisionDirection_ = false;
    }
    playerCapsuleRadius_ = std::isfinite(playerCapsuleRadius_)
                               ? std::clamp(playerCapsuleRadius_, 0.15f, 1.2f)
                               : 0.45f;
    playerCapsuleHeight_ = std::isfinite(playerCapsuleHeight_)
                               ? std::clamp(playerCapsuleHeight_, 0.8f, 3.5f)
                               : 1.85f;
    // フレーム落ちでばね積分が発散しないよう、経過時間を上限で切る。
    deltaTime = std::isfinite(deltaTime)
                    ? std::clamp(deltaTime, 0.0f, 1.0f / 20.0f)
                    : 0.0f;
    SetCameraNearFar(0.1f, 1200.0f);
    const CameraTuning tuning = tuningConfig_ != nullptr
                                    ? tuningConfig_->GetValues().camera
                                    : CameraTuning{};

    VECTOR desiredPosition;
    const float aimBlend = std::clamp(aimFrame.blend, 0.0f, 1.0f);
    const float aimRate = aimBlend * aimBlend * (3.0f - 2.0f * aimBlend);
    // 空中コインを収める自動調整は急に効かせず、平滑化して上限で止める。
    {
        const float targetZoomRate =
            std::clamp(aimFrame.coinZoomRate, 0.0f, 1.0f) * aimRate;
        const float zoomBlend = 1.0f - std::exp(-5.0f * deltaTime);
        smoothedCoinZoomRate_ +=
            (targetZoomRate - smoothedCoinZoomRate_) * zoomBlend;
        smoothedCoinZoomRate_ =
            std::clamp(smoothedCoinZoomRate_, 0.0f, 1.0f);
    }
    const CoinTuning coinTuning = tuningConfig_ != nullptr
                                      ? tuningConfig_->GetValues().coin
                                      : CoinTuning{};
    const float sensitivityScale =
        1.0f + (tuning.aimSensitivityScale - 1.0f) * aimRate;
    // 反動はばねで戻し、照準だけを一時的に跳ね上げる。
    {
        const float stiffness = 90.0f;
        const float damping = 14.0f;
        recoilVelocity_ +=
            (-recoilOffset_ * stiffness - recoilVelocity_ * damping) *
            deltaTime;
        recoilOffset_ += recoilVelocity_ * deltaTime;
        recoilOffset_ = std::clamp(recoilOffset_, -0.12f, 0.05f);
    }
    const float effectivePitch = pitch_ + recoilOffset_;
    const float minimumHeightAbovePlayer =
        kMinimumHeightAbovePlayer +
        (0.85f - kMinimumHeightAbovePlayer) * aimRate;

    if (isTrackingTarget) {
        if (input.isMouseLookEnabled) {
            // 追跡中も中央へ戻しておき、解除直後の視点の跳びを防ぐ。
            int screenWidth = 1280;
            int screenHeight = 720;
            GetDrawScreenSize(&screenWidth, &screenHeight);
            SetMousePoint(screenWidth / 2, screenHeight / 2);
            hasMouseCenter_ = true;
        } else {
            hasMouseCenter_ = false;
        }
        // 追跡中は対象方向を基準に肩越し位置を決める。
        VECTOR playerToTarget = VSub(targetPosition, playerPosition);
        const float distance = VSize(playerToTarget);
        playerToTarget = distance > 0.0001f
                             ? VScale(playerToTarget, 1.0f / distance)
                             : VGet(0.0f, 0.0f, 1.0f);

        VECTOR forwardXZ = VGet(playerToTarget.x, 0.0f, playerToTarget.z);
        const float forwardLength = VSize(forwardXZ);
        forwardXZ = forwardLength > 0.0001f
                        ? VScale(forwardXZ, 1.0f / forwardLength)
                        : VGet(0.0f, 0.0f, 1.0f);

        VECTOR rightXZ = VGet(forwardXZ.z, 0.0f, -forwardXZ.x);
        const float rightLength = VSize(rightXZ);
        rightXZ = rightLength > 0.0001f ? VScale(rightXZ, 1.0f / rightLength)
                                        : VGet(1.0f, 0.0f, 0.0f);

        // 対象に近い側の肩を選ぶ。正面付近で符号が反転して
        // 目標位置が跳ばないよう、ヒステリシスと平滑化を入れる。
        const VECTOR playerToTargetXZ = VGet(targetPosition.x - playerPosition.x, 0.0f, targetPosition.z - playerPosition.z);
        const float sideBias = VDot(playerToTargetXZ, rightXZ);
        const float sideBiasRate =
            sideBias / std::max(0.001f, VSize(playerToTargetXZ));
        if (sideBiasRate > 0.25f) {
            lockOnSideSign_ = 1.0f;
        } else if (sideBiasRate < -0.25f) {
            lockOnSideSign_ = -1.0f;
        }
        const float desiredSideOffset =
            lockOnSideSign_ * tuning.lockOnSideOffset;
        if (!hasLockOnSideOffset_) {
            lockOnSideOffset_ = desiredSideOffset;
            hasLockOnSideOffset_ = true;
        } else {
            const float sideBlend = 1.0f - std::exp(-6.0f * deltaTime);
            lockOnSideOffset_ +=
                (desiredSideOffset - lockOnSideOffset_) * sideBlend;
        }

        // 対象が遠いほど引き、プレイヤーと対象が同時に入る距離に置く。
        const float targetDistance = VSize(playerToTargetXZ);
        const float backDistance = std::clamp(
            6.0f + targetDistance * 0.14f, tuning.lockOnMinimumDistance,
            tuning.lockOnMaximumDistance);
        const VECTOR cameraOffset =
            VAdd(VScale(forwardXZ, -backDistance),
                 VAdd(VScale(rightXZ, lockOnSideOffset_),
                      VGet(0.0f, tuning.lockOnHeight, 0.0f)));
        desiredPosition = VAdd(playerPosition, cameraOffset);
        // ロックオン対象の体の中心そのものを見る。中間点を見ると
        // 対象が画面中心から外れ、頭上や足元を追っているように
        // 見える。カメラ位置の決定（肩越し・距離・壁回避）は
        // 従来どおりで、注視点だけを対象中心へ合わせる。
        targetPosition_ = targetPosition;
        // 自由視点へ戻った瞬間に視点が跳ばないよう、オービット状態を同期する。
        yaw_ = std::atan2(-forwardXZ.x, -forwardXZ.z);
        pitch_ = 0.12f;
    } else {
        if (!input.isMouseLookEnabled) {
            // オプション表示中などはマウス固定を抜く。再開時は
            // 中央へ戻してから視点操作を始めるため、基準を捨てる。
            hasMouseCenter_ = false;
        }
        if (wasTrackingTarget_) {
            // 追跡解除直後は現在の視線方向をオービット状態として引き継ぐ。
            const VECTOR viewDirection = VSub(targetPosition_, position_);
            VECTOR viewXZ = VGet(viewDirection.x, 0.0f, viewDirection.z);
            const float horizontalLength = VSize(viewXZ);
            if (horizontalLength > 0.001f) {
                viewXZ = VScale(viewXZ, 1.0f / horizontalLength);
                yaw_ = std::atan2(-viewXZ.x, -viewXZ.z);
            }
            const float distance = VSize(viewDirection);
            if (distance > 0.001f) {
                const float sine = std::clamp(
                    (position_.y - targetPosition_.y) / distance, -1.0f, 1.0f);
                pitch_ = std::asin(sine);
            }
        }
        {
            if (input.isCameraStickActive) {
                yaw_ += input.cameraStickX * tuning.stickYawSpeed *
                        sensitivityScale * deltaTime;
                pitch_ += -input.cameraStickY * tuning.stickPitchSpeed *
                          sensitivityScale * deltaTime;
                if (input.isMouseLookEnabled) {
                    // マウスへ戻った瞬間に視点が跳ばないよう、
                    // スティック操作中も中央へ戻しておく。
                    int screenWidth = 1280;
                    int screenHeight = 720;
                    GetDrawScreenSize(&screenWidth, &screenHeight);
                    SetMousePoint(screenWidth / 2, screenHeight / 2);
                    hasMouseCenter_ = true;
                }
            } else if (input.isMouseLookEnabled) {
                int screenWidth = 1280;
                int screenHeight = 720;
                GetDrawScreenSize(&screenWidth, &screenHeight);

                int mouseX = 0;
                int mouseY = 0;
                GetMousePoint(&mouseX, &mouseY);

                const int centerX = screenWidth / 2;
                const int centerY = screenHeight / 2;

                if (!hasMouseCenter_) {
                    SetMousePoint(centerX, centerY);
                    hasMouseCenter_ = true;
                    mouseX = centerX;
                    mouseY = centerY;
                }

                const int mouseDeltaX = mouseX - centerX;
                const int mouseDeltaY = mouseY - centerY;

                // 右へ動かすと右を向き、上へ動かすと上を向く。
                // 画面中央へ戻すことで、端に張り付いて回転が止まるのを防ぐ。
                yaw_ += static_cast<float>(mouseDeltaX) *
                        tuning.mouseSensitivity * sensitivityScale;
                pitch_ += static_cast<float>(mouseDeltaY) *
                          tuning.mouseSensitivity * sensitivityScale;

                SetMousePoint(centerX, centerY);
            }

            pitch_ = std::clamp(pitch_,
                                DegreesToRadians(tuning.pitchMinimumDegrees),
                                DegreesToRadians(tuning.pitchMaximumDegrees));

            const float cosPitch = std::cos(effectivePitch);
            const float sinPitch = std::sin(effectivePitch);
            const float cosYaw = std::cos(yaw_);
            const float sinYaw = std::sin(yaw_);

            const float orbitRadius = tuning.normalDistance;
            const VECTOR offset = VGet(orbitRadius * cosPitch * sinYaw,
                                       orbitRadius * sinPitch,
                                       orbitRadius * cosPitch * cosYaw);
            // 左右オフセットは、注視方向に対して右肩側へ寄せる。
            const VECTOR viewForwardXZ =
                VGet(-sinYaw, 0.0f, -cosYaw);
            const VECTOR viewRightXZ =
                VGet(viewForwardXZ.z, 0.0f, -viewForwardXZ.x);
            desiredPosition = VAdd(
                playerPosition,
                VAdd(VGet(offset.x, offset.y + tuning.normalHeight, offset.z),
                     VScale(viewRightXZ, tuning.normalSideOffset)));
            targetPosition_ =
                VAdd(playerPosition, VGet(0.0f, tuning.normalHeight, 0.0f));
        }
    }

    if (aimRate > 0.001f) {
        // 肩越し構え。アンカーは頭・肩ボーン由来で、横オフセットも
        // モデル寸法から決まるため、差し替えても構図が崩れにくい。
        VECTOR aimForward;
        if (isTrackingTarget) {
            VECTOR toTarget = VSub(targetPosition, playerPosition);
            const float length = VSize(toTarget);
            aimForward = length > 0.0001f
                             ? VScale(toTarget, 1.0f / length)
                             : VGet(0.0f, 0.0f, 1.0f);
        } else {
            aimForward = VGet(-std::cos(effectivePitch) * std::sin(yaw_),
                              -std::sin(effectivePitch),
                              -std::cos(effectivePitch) * std::cos(yaw_));
        }
        VECTOR aimRight = VCross(VGet(0.0f, 1.0f, 0.0f), aimForward);
        const float rightLength = VSize(aimRight);
        aimRight = rightLength > 0.0001f
                       ? VScale(aimRight, 1.0f / rightLength)
                       : VGet(1.0f, 0.0f, 0.0f);
        // 肩ボーン由来のアンカーはアニメーションで細かく揺れるため、
        // プレイヤー基準の高さと横位置だけを平滑化して使う。
        const float rawAnchorHeight = aimFrame.anchor.y - playerPosition.y;
        if (!hasSmoothedAim_) {
            smoothedAimAnchorHeight_ = rawAnchorHeight;
            smoothedAimSideOffset_ = aimFrame.sideOffset;
            hasSmoothedAim_ = true;
        } else {
            const float anchorBlend = 1.0f - std::exp(-10.0f * deltaTime);
            smoothedAimAnchorHeight_ +=
                (rawAnchorHeight - smoothedAimAnchorHeight_) * anchorBlend;
            smoothedAimSideOffset_ +=
                (aimFrame.sideOffset - smoothedAimSideOffset_) * anchorBlend;
        }
        const VECTOR anchor =
            VGet(playerPosition.x,
                 playerPosition.y + smoothedAimAnchorHeight_,
                 playerPosition.z);
        const float aimDistance =
            tuning.aimDistance +
            std::max(0.0f, coinTuning.autoZoomDistance) *
                smoothedCoinZoomRate_;
        const VECTOR aimDesired = VAdd(
            VSub(anchor, VScale(aimForward, aimDistance)),
            VScale(aimRight, smoothedAimSideOffset_));
        const VECTOR aimTarget =
            VAdd(anchor, VScale(aimForward, 12.0f));
        desiredPosition = VAdd(
            VScale(desiredPosition, 1.0f - aimRate),
            VScale(aimDesired, aimRate));
        if (!isTrackingTarget) {
            targetPosition_ = VAdd(VScale(targetPosition_, 1.0f - aimRate),
                                   VScale(aimTarget, aimRate));
        }
    }

    // 壁判定の起点（ピボット）は注視点ではなくプレイヤー側に置く。
    // 構え時の注視点は前方12mにあるため、そこを起点にすると
    // 前方の障害物でカメラが大きく跳んでしまう。
    VECTOR pivotPosition = VAdd(
        playerPosition,
        VGet(0.0f, isTrackingTarget ? 1.25f : tuning.normalHeight, 0.0f));
    if (aimRate > 0.001f && hasSmoothedAim_) {
        const VECTOR anchor =
            VGet(playerPosition.x,
                 playerPosition.y + smoothedAimAnchorHeight_,
                 playerPosition.z);
        pivotPosition = VAdd(VScale(pivotPosition, 1.0f - aimRate),
                             VScale(anchor, aimRate));
    }
    {
        // 目標位置を壁の手前へ寄せる。寄せ・戻しとも速度上限付きで
        // 滑らかにし、戻しにはヒステリシスを入れて往復を止める。
        const VECTOR toDesired = VSub(desiredPosition, pivotPosition);
        const float desiredDistance = VSize(toDesired);
        if (desiredDistance > 0.0001f) {
            const VECTOR direction =
                VScale(toDesired, 1.0f / desiredDistance);
            const ObstacleHit hit = NearestObstacle(
                pivotPosition, direction, desiredDistance,
                obstacleCapsules_);
            const float allowedDistance =
                AllowedDistance(hit, desiredDistance);
            // 寄せは速く、戻しは遅く。回転でレイが障害物の角を
            // かすめると許容距離が毎フレーム跳ぶため、戻しに
            // 不感帯と保持時間を入れて往復を止める。向きが大きく
            // 変わった場合も即座に切り替えず、同じ寄せ・戻しの
            // 速度上限で追わせる（即時切替が旋回時の跳びの原因）。
            collisionHoldTimer_ =
                std::max(0.0f, collisionHoldTimer_ - deltaTime);
            if (collisionLimit_ < 0.0f ||
                !std::isfinite(collisionLimit_)) {
                collisionLimit_ = allowedDistance;
            } else if (allowedDistance < collisionLimit_ - 0.05f) {
                // 壁へ近づくときは速めに、ただし一瞬では切り替えない。
                // 敵は動くため、寄せを遅くして相手の移動に振り回され
                // ないようにする。
                const float approachRate = hit.isEnemy ? 8.0f : 14.0f;
                const float approachSpeed = hit.isEnemy ? 6.0f : 16.0f;
                const float step =
                    (collisionLimit_ - allowedDistance) *
                    (1.0f - std::exp(-approachRate * deltaTime));
                collisionLimit_ -=
                    std::min(step, approachSpeed * deltaTime + 0.001f);
                collisionLimit_ =
                    std::max(collisionLimit_, allowedDistance);
                // 寄せた直後は戻さない。角をかすめてレイが外れた
                // 瞬間に戻し始めると、寄せと戻しが交互に効く。
                collisionHoldTimer_ = 0.22f;
            } else if (collisionHoldTimer_ <= 0.0f &&
                       allowedDistance >
                           collisionLimit_ +
                               (hit.isEnemy ? 0.45f : 0.30f)) {
                // 離れたらゆっくり戻す。戻し速度はエディタの
                // 「Camera: 通常」→「障害物から戻る速さ」で調整できる。
                // 障害物が無くなった場合は少し速く戻し、構え解除や
                // 旋回で距離が戻るまで長く待たせない。
                const float baseReleaseSpeed = std::clamp(
                    tuning.collisionReleaseSpeed, 0.5f, 12.0f);
                const float releaseSpeed =
                    hit.distance >= 0.0f
                        ? (hit.isEnemy ? baseReleaseSpeed * 0.6f
                                       : baseReleaseSpeed)
                        : baseReleaseSpeed * 1.8f;
                const float step =
                    (allowedDistance - collisionLimit_) *
                    (1.0f - std::exp(-2.2f * deltaTime));
                collisionLimit_ +=
                    std::min(step, releaseSpeed * deltaTime + 0.001f);
                collisionLimit_ =
                    std::min(collisionLimit_, allowedDistance);
            }
            collisionDirection_ = direction;
            hasCollisionDirection_ = true;
            collisionLimit_ = std::clamp(
                collisionLimit_, 0.02f,
                std::max(0.02f, desiredDistance));
            if (desiredDistance > collisionLimit_) {
                desiredPosition = VAdd(
                    pivotPosition, VScale(direction, collisionLimit_));
            }
        }
    }

    // 目標位置自体を地面とプレイヤーの内側へ置かない。ここで無理な
    // 目標を作ると、ばねが数秒かけてめり込みと押し戻しを繰り返す。
    desiredPosition = FiniteVectorOr(desiredPosition, position_);
    {
        const float supportHeight = Arena::SupportHeight(
            desiredPosition.x, desiredPosition.z, playerPosition.y);
        const float minimumDesiredHeight =
            std::max(supportHeight + 0.55f,
                     playerPosition.y + minimumHeightAbovePlayer * 0.55f);
        // 台やスロープの縁を横切ると下限が段差状に跳び、目標位置が
        // 上下に跳ねる。上がる時は速く（めり込み防止）、下がる時は
        // 遅く追わせて段差をならす。
        if (!hasSmoothedDesiredFloor_) {
            smoothedDesiredFloorY_ = minimumDesiredHeight;
            hasSmoothedDesiredFloor_ = true;
        } else {
            const float floorRate =
                minimumDesiredHeight > smoothedDesiredFloorY_ ? 18.0f
                                                               : 4.0f;
            smoothedDesiredFloorY_ +=
                (minimumDesiredHeight - smoothedDesiredFloorY_) *
                (1.0f - std::exp(-floorRate * deltaTime));
        }
        desiredPosition.y =
            std::max(desiredPosition.y, smoothedDesiredFloorY_);
    }

    // 障害物で距離が潰れている間はばねを弱く・重くし、目標位置の
    // 小さな切り替わりで速度が溜まって跳ね回らないようにする。
    const bool isCollisionConstrained =
        collisionLimit_ >= 0.0f && collisionLimit_ < 2.5f;
    const float stiffness =
        isCollisionConstrained
            ? 55.0f
            : (isTrackingTarget ? kLockOnSpringStiffness
                                : kSpringStiffness);
    const float damping =
        isCollisionConstrained
            ? 18.0f
            : (isTrackingTarget ? kLockOnSpringDamping : kSpringDamping);
    // ばねは細かく分けて積分し、フレーム落ちでも発散させない。
    {
        const int subSteps = std::clamp(
            static_cast<int>(std::ceil(deltaTime * 240.0f)), 1, 12);
        const float stepTime = deltaTime / static_cast<float>(subSteps);
        for (int step = 0; step < subSteps; ++step) {
            const VECTOR displacement = VSub(position_, desiredPosition);
            const VECTOR acceleration =
                VAdd(VScale(displacement, -stiffness),
                     VScale(velocity_, -damping));
            velocity_ = VAdd(velocity_, VScale(acceleration, stepTime));
            const float speed = VSize(velocity_);
            // 構え中や壁・敵に挟まれた状態では速度上限を下げ、
            // ばねが跳ね回って暴走しないようにする。
            // 衝突で距離が潰れている間はさらに上限を下げ、囲まれた
            // 状態でばねの速度が溜まって跳ね回らないようにする。
            const bool isConstrained =
                collisionLimit_ >= 0.0f && collisionLimit_ < 2.5f;
            // 上限が高すぎると、回転で跳んだ目標位置へ一気に
            // 飛んで跳ね返る。旋回に追いつく範囲で抑える。
            const float kMaximumCameraSpeed =
                isConstrained ? 5.0f
                              : (aimRate > 0.001f ? 13.0f : 22.0f);
            if (speed > kMaximumCameraSpeed) {
                velocity_ =
                    VScale(velocity_, kMaximumCameraSpeed / speed);
            }
            position_ = VAdd(position_, VScale(velocity_, stepTime));
        }
    }
    // 積分後の最終防衛。ここでは速度制限付きの寄せに留めず、その
    // フレームで壁・障害物・敵・プレイヤーの内側から必ず出す。
    // 寄せを遅らせると、めり込んだまま数秒真っ暗になるためである。
    // 通常の寄せ・戻しは目標位置側で滑らかにしてあるので、ここは
    // 侵入した分だけを戻す安全弁として働く。
    const VECTOR playerCapsuleBottom = VAdd(
        playerPosition, VGet(0.0f, playerCapsuleRadius_, 0.0f));
    const VECTOR playerCapsuleTop = VAdd(
        playerPosition,
        VGet(0.0f,
             std::max(playerCapsuleRadius_,
                      playerCapsuleHeight_ - playerCapsuleRadius_),
             0.0f));
    // applyFeedbackは本体位置のときだけ真。揺れ込みの描画位置で
    // 寄せ距離や逃がし判定を進めると、本体の状態とずれる。
    auto resolveCameraPosition = [&](VECTOR& position, VECTOR& velocity,
                                     bool applyFeedback) {
        if (!IsFiniteVector(position)) {
            position = VAdd(playerPosition, VGet(0.0f, 3.4f, -9.5f));
            velocity = VGet(0.0f, 0.0f, 0.0f);
        }
        velocity = FiniteVectorOr(velocity, VGet(0.0f, 0.0f, 0.0f));
        const VECTOR positionBeforeResolve = position;

        for (int pass = 0; pass < 4; ++pass) {
            bool changed = false;

            // 足場より下へ入らない。
            const float floorHeight =
                Arena::SupportHeight(position.x, position.z,
                                     std::max(position.y, playerPosition.y)) +
                0.35f;
            if (position.y < floorHeight) {
                position.y = floorHeight;
                velocity.y = std::max(velocity.y, 0.0f);
                changed = true;
            }

            // プレイヤーと敵のカプセルから押し出す。敵がカメラへ
            // 移動してきた場合も、線分判定だけでは拾えないため必要。
            changed = PushOutOfCapsule(position, velocity,
                                       playerCapsuleBottom,
                                       playerCapsuleTop,
                                       playerCapsuleRadius_, 0.22f) ||
                      changed;
            for (const CameraObstacleCapsule& capsule : obstacleCapsules_) {
                if (IsFiniteVector(capsule.bottom) &&
                    IsFiniteVector(capsule.top) &&
                    std::isfinite(capsule.radius)) {
                    changed = PushOutOfCapsule(position, velocity,
                                               capsule.bottom, capsule.top,
                                               capsule.radius, 0.22f) ||
                              changed;
                }
            }

            // 最後にピボットからカメラへの線分で遮蔽を判定する。
            // 押し出しで壁の向こうへ出た場合も、ここで手前へ戻す。
            const VECTOR toCamera = VSub(position, pivotPosition);
            const float cameraDistance = VSize(toCamera);
            if (cameraDistance > 0.0001f) {
                const VECTOR direction =
                    VScale(toCamera, 1.0f / cameraDistance);
                const ObstacleHit hit = NearestObstacle(
                    pivotPosition, direction, cameraDistance,
                    obstacleCapsules_);
                if (hit.distance >= 0.0f &&
                    hit.distance < cameraDistance - 0.01f) {
                    const float safeDistance =
                        AllowedDistance(hit, cameraDistance);
                    if (safeDistance < cameraDistance) {
                        position = VAdd(
                            pivotPosition,
                            VScale(direction, safeDistance));
                        const float velocityAlongWall =
                            VDot(velocity, direction);
                        if (velocityAlongWall > 0.0f) {
                            velocity = VSub(
                                velocity,
                                VScale(direction, velocityAlongWall));
                        }
                        velocity = VScale(velocity, 0.85f);
                        changed = true;
                    }
                }
            }
            if (!changed) {
                break;
            }
        }

        // 壁とプレイヤーに挟まれて通常の押し出しが競合する場合は、
        // 頭上・左右・斜め上へ逃がせる場所を探す。どこにも逃がせない
        // 場合だけピボット付近に留め、プレイヤーの近接フェードで守る。
        const float playerDistance = PointCapsuleDistance(
            position, playerCapsuleBottom, playerCapsuleTop, nullptr);
        // 1フレームだけの侵入で逃がし先へ跳ばすと、ばねが元の
        // 目標へ戻そうとして往復する。深く入った場合か、侵入が
        // 数フレーム続いた場合だけ逃がす。それまでは近接フェードで守る。
        const bool isInsidePlayer =
            playerDistance < playerCapsuleRadius_ + 0.10f;
        if (applyFeedback) {
            escapePersistFrames_ =
                isInsidePlayer ? escapePersistFrames_ + 1 : 0;
        }
        const bool shouldEscape =
            isInsidePlayer &&
            (playerDistance < playerCapsuleRadius_ * 0.6f ||
             escapePersistFrames_ >= 4);
        if (shouldEscape) {
            VECTOR backDirection = VSub(desiredPosition, pivotPosition);
            backDirection.y = 0.0f;
            const float backLength = VSize(backDirection);
            backDirection = backLength > 0.0001f
                                ? VScale(backDirection, 1.0f / backLength)
                                : VScale(lastForwardXZ_, -1.0f);
            const VECTOR sideDirection =
                VGet(backDirection.z, 0.0f, -backDirection.x);
            const float escapeHeight =
                playerPosition.y + playerCapsuleHeight_ + 0.45f;
            const VECTOR candidates[] = {
                VGet(playerPosition.x, escapeHeight, playerPosition.z),
                VAdd(pivotPosition,
                     VAdd(VScale(sideDirection, 1.05f),
                          VGet(0.0f, 0.35f, 0.0f))),
                VAdd(pivotPosition,
                     VAdd(VScale(sideDirection, -1.05f),
                          VGet(0.0f, 0.35f, 0.0f))),
                VAdd(pivotPosition,
                     VAdd(VScale(backDirection, 0.75f),
                          VGet(0.0f, 1.15f, 0.0f))),
            };
            bool foundEscape = false;
            float bestScore = 1.0e30f;
            VECTOR bestCandidate = position;
            for (const VECTOR& candidate : candidates) {
                if (!IsFiniteVector(candidate)) {
                    continue;
                }
                const float candidatePlayerDistance = PointCapsuleDistance(
                    candidate, playerCapsuleBottom, playerCapsuleTop,
                    nullptr);
                if (candidatePlayerDistance <
                    playerCapsuleRadius_ + 0.18f) {
                    continue;
                }
                bool insideEnemy = false;
                for (const CameraObstacleCapsule& capsule :
                     obstacleCapsules_) {
                    if (PointCapsuleDistance(candidate, capsule.bottom,
                                             capsule.top, nullptr) <
                        capsule.radius + 0.18f) {
                        insideEnemy = true;
                        break;
                    }
                }
                if (insideEnemy) {
                    continue;
                }
                const float candidateFloor =
                    Arena::SupportHeight(candidate.x, candidate.z,
                                         candidate.y) +
                    0.35f;
                if (candidate.y < candidateFloor) {
                    continue;
                }
                const VECTOR toCandidate = VSub(candidate, pivotPosition);
                const float candidateDistance = VSize(toCandidate);
                if (candidateDistance <= 0.0001f) {
                    continue;
                }
                const ObstacleHit hit = NearestObstacle(
                    pivotPosition,
                    VScale(toCandidate, 1.0f / candidateDistance),
                    candidateDistance, obstacleCapsules_);
                if (hit.distance >= 0.0f &&
                    hit.distance < candidateDistance - 0.05f) {
                    continue;
                }
                const float score =
                    VSize(VSub(candidate, desiredPosition));
                if (score < bestScore) {
                    bestScore = score;
                    bestCandidate = candidate;
                    foundEscape = true;
                }
            }
            if (foundEscape) {
                position = bestCandidate;
                velocity = VScale(velocity, 0.25f);
            }
        }

        // 極端な距離と速度を残さない。次フレームのばねが暴走する
        // 入口になるため、ここで上限へ戻す。
        const VECTOR fromPlayer = VSub(position, playerPosition);
        const float distanceFromPlayer = VSize(fromPlayer);
        constexpr float kMaximumDistanceFromPlayer = 32.0f;
        if (distanceFromPlayer > kMaximumDistanceFromPlayer) {
            position = VAdd(
                playerPosition,
                VScale(fromPlayer,
                       kMaximumDistanceFromPlayer / distanceFromPlayer));
            velocity = VScale(velocity, 0.25f);
        }
        const float speed = VSize(velocity);
        constexpr float kAbsoluteMaximumCameraSpeed = 24.0f;
        if (speed > kAbsoluteMaximumCameraSpeed) {
            velocity = VScale(velocity,
                              kAbsoluteMaximumCameraSpeed / speed);
        }
        if (!IsFiniteVector(position)) {
            position = VAdd(playerPosition, VGet(0.0f, 3.4f, -9.5f));
            velocity = VGet(0.0f, 0.0f, 0.0f);
        }
        if (applyFeedback) {
            const float correctionDistance =
                VSize(VSub(position, positionBeforeResolve));
            if (correctionDistance > 0.05f) {
                // 硬い押し戻しを受けた直後に速度を残すと、次フレームに
                // また障害物へ入って押し戻され、フレーム単位で往復する。
                // 速度を落とし、寄せ距離も実際の位置へ合わせて、
                // 目標位置側が外へ引っ張り戻さないようにする。
                velocity = VScale(velocity, 0.55f);
                const float resolvedDistance =
                    VSize(VSub(position, pivotPosition));
                if (collisionLimit_ < 0.0f ||
                    resolvedDistance < collisionLimit_) {
                    collisionLimit_ =
                        std::max(0.02f, resolvedDistance);
                }
                collisionHoldTimer_ =
                    std::max(collisionHoldTimer_, 0.22f);
            }
        }
    };
    resolveCameraPosition(position_, velocity_, true);

    // 注視点がカメラへ重なると視線方向が不安定になる。現在の向きを
    // 保ったまま、最低限の距離だけ注視点を先へ置く。
    targetPosition_ = FiniteVectorOr(
        targetPosition_, VAdd(playerPosition, VGet(0.0f, 1.35f, 0.0f)));
    {
        const VECTOR toTarget = VSub(targetPosition_, position_);
        const float targetDistance = VSize(toTarget);
        if (targetDistance < 0.75f) {
            const VECTOR forward = targetDistance > 0.0001f
                                       ? VScale(toTarget,
                                                1.0f / targetDistance)
                                       : lastForwardXZ_;
            targetPosition_ = VAdd(position_, VScale(forward, 0.75f));
        }
    }

    wasTrackingTarget_ = isTrackingTarget;
    const float baseFieldOfViewDegrees =
        isTrackingTarget ? tuning.lockOnFieldOfViewDegrees
                         : tuning.normalFieldOfViewDegrees;
    const float targetFieldOfView = DegreesToRadians(
        baseFieldOfViewDegrees +
        (tuning.aimFieldOfViewDegrees - baseFieldOfViewDegrees) * aimRate +
        std::max(0.0f, coinTuning.autoZoomFieldOfViewDegrees) *
            smoothedCoinZoomRate_ +
        6.0f * std::clamp(dashRate_, 0.0f, 1.0f));
    const float fieldOfViewBlendRate = 1.0f - std::pow(0.001f, deltaTime);
    fieldOfView_ += (targetFieldOfView - fieldOfView_) * fieldOfViewBlendRate;
    {
        // 画角パンチは減衰ばねで戻す。寄り過ぎて視界が狭くならないよう上限を置く。
        const float stiffness = 260.0f;
        const float damping = 24.0f;
        fovPunchVelocity_ +=
            (-stiffness * fovPunch_ - damping * fovPunchVelocity_) * deltaTime;
        fovPunch_ = std::clamp(fovPunch_ + fovPunchVelocity_ * deltaTime,
                               -0.055f, 0.055f);
    }
    SetupCamera_Perspective(fieldOfView_ + fovPunch_);
    // 壁判定はピボット基準で積分前後に済ませてある。注視点を起点に
    // すると構え時に前方12mから測ることになり跳ねるため、ここでは
    // 行わない。
    // 揺れはばねの状態へ混ぜず、描画位置へだけ短時間加える。
    VECTOR drawPosition = position_;
    VECTOR drawTargetPosition = targetPosition_;
    if (shakeTimer_ > 0.0f && shakeDuration_ > 0.0f) {
        const float decay = shakeTimer_ / shakeDuration_;
        // 最初に強く跳ね、後半は急速に収める。長く揺れ続けると狙いが読めない。
        const float envelope = decay * decay * (3.0f - 2.0f * decay);
        const float phase = shakePhaseSeed_ + shakeTimer_ * 110.0f;
        const float amplitude =
            std::clamp(shakeAmount_, 0.0f, 0.17f) * envelope;
        drawPosition.x += std::sin(phase) * amplitude;
        drawPosition.y += std::cos(phase * 1.31f) * amplitude * 0.72f;
        // 注視点も逆位相で少しだけ動かすと、平行移動ではなく
        // 画面そのものが弾ける揺れになる。量は位置より小さく保つ。
        drawTargetPosition.x -= std::sin(phase) * amplitude * 0.55f;
        drawTargetPosition.y -= std::cos(phase * 1.31f) * amplitude * 0.38f;
        shakeTimer_ = std::max(0.0f, shakeTimer_ - deltaTime);
        if (shakeTimer_ <= 0.0f) {
            shakeAmount_ = 0.0f;
        }
    }
    drawTargetPosition_ = drawTargetPosition;
    {
        VECTOR drawVelocity = VGet(0.0f, 0.0f, 0.0f);
        resolveCameraPosition(drawPosition, drawVelocity, false);
    }
    drawPosition_ = drawPosition;
    ApplyCamera();

    VECTOR forward = VSub(targetPosition_, position_);
    forward.y = 0.0f;
    const float forwardLength = std::sqrt(forward.x * forward.x + forward.z * forward.z);
    if (forwardLength > 0.0001f) {
        lastForwardXZ_ = VGet(forward.x / forwardLength, 0.0f, forward.z / forwardLength);
    }
}

void CameraRig::ApplyCamera() const
{
    SetCameraNearFar(0.1f, 1200.0f);
    SetupCamera_Perspective(fieldOfView_ + fovPunch_);
    SetCameraPositionAndTarget_UpVecY(drawPosition_, drawTargetPosition_);
}

VECTOR CameraRig::GetForwardXZ() const
{
    VECTOR forward = VSub(targetPosition_, position_);
    forward.y = 0.0f;
    const float length = std::sqrt(forward.x * forward.x + forward.z * forward.z);
    if (length < 0.0001f) {
        // 真上視点など前方を決められない場合は、直前の向きを維持する。
        return lastForwardXZ_;
    }
    return VGet(forward.x / length, 0.0f, forward.z / length);
}

void CameraRig::SetOrbitView(const VECTOR& position, const VECTOR& target)
{
    position_ = FiniteVectorOr(position, VGet(0.0f, 3.4f, -9.5f));
    drawPosition_ = position_;
    targetPosition_ = FiniteVectorOr(target, VGet(0.0f, 1.35f, 0.0f));
    drawTargetPosition_ = targetPosition_;
    velocity_ = VGet(0.0f, 0.0f, 0.0f);
    const VECTOR forward = VSub(targetPosition_, position_);
    const float length =
        std::sqrt(forward.x * forward.x + forward.z * forward.z);
    if (length > 0.0001f) {
        lastForwardXZ_ = VGet(forward.x / length, 0.0f, forward.z / length);
    }
}
