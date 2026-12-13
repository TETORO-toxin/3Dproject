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
constexpr float kSpringStiffness = 110.0f;
constexpr float kSpringDamping = 21.0f;
constexpr float kLockOnSpringStiffness = 140.0f;
constexpr float kLockOnSpringDamping = 24.0f;
/// @brief 度をラジアンへ変換する。
float DegreesToRadians(float degrees)
{
    return degrees * DX_PI_F / 180.0f;
}
// アリーナは平坦な地面（y=0）を前提とする。
constexpr float kMinimumHeightAboveGround = 1.0f;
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
    if (hit.distance < 0.0f) {
        return desiredDistance;
    }
    const float minimum = hit.isEnemy ? 1.4f : 0.55f;
    return std::clamp(hit.distance - 0.45f, minimum, desiredDistance);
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
    isFrozenAbovePlayer_ = false;
    wasTrackingTarget_ = false;
    fieldOfView_ = DegreesToRadians(
        tuningConfig_ != nullptr
            ? tuningConfig_->GetValues().camera.normalFieldOfViewDegrees
            : CameraTuning{}.normalFieldOfViewDegrees);
    shakeTimer_ = 0.0f;
    shakeDuration_ = 0.0f;
    shakeAmount_ = 0.0f;
    recoilOffset_ = 0.0f;
    recoilVelocity_ = 0.0f;
    collisionLimit_ = -1.0f;
    hasCollisionDirection_ = false;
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

void CameraRig::AddShake(float amount)
{
    // 強い揺れを優先し、連射で揺れが際限なく積み上がらないようにする。
    shakeAmount_ = std::max(shakeAmount_, amount);
    shakeDuration_ = 0.16f;
    shakeTimer_ = shakeDuration_;
}

void CameraRig::AddRecoil(float amount)
{
    recoilVelocity_ -= std::max(0.0f, amount) * 14.0f;
}

void CameraRig::Update(const VECTOR& playerPosition,
                       const VECTOR& targetPosition,
                       bool isTrackingTarget,
                       const InputState& input,
                       float deltaTime,
                       const AimCameraFrame& aimFrame)
{
    // フレーム落ちでばね積分が発散しないよう、経過時間を上限で切る。
    deltaTime = std::clamp(deltaTime, 0.0f, 1.0f / 20.0f);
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
        // 対象だけではなく、プレイヤーとの中間寄りを見る。
        VECTOR lookPosition = VAdd(playerPosition, VScale(VSub(targetPosition, playerPosition), 0.52f));
        lookPosition.y = std::max(lookPosition.y, playerPosition.y + 1.25f);
        targetPosition_ = lookPosition;
        isFrozenAbovePlayer_ = false;
        // 自由視点へ戻った瞬間に視点が跳ばないよう、オービット状態を同期する。
        yaw_ = std::atan2(-forwardXZ.x, -forwardXZ.z);
        pitch_ = 0.12f;
    } else {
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
            isFrozenAbovePlayer_ = false;
        }
        if (isFrozenAbovePlayer_) {
            // 真上固定中は回転入力を受け付けず、現在の位置を維持する。
            desiredPosition = position_;
        } else {
            if (input.isCameraStickActive) {
                yaw_ += input.cameraStickX * tuning.stickYawSpeed *
                        sensitivityScale * deltaTime;
                pitch_ += -input.cameraStickY * tuning.stickPitchSpeed *
                          sensitivityScale * deltaTime;
            } else {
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

    if (aimRate > 0.001f && !isFrozenAbovePlayer_) {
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
        if (desiredDistance > 0.0001f && !isFrozenAbovePlayer_) {
            const VECTOR direction =
                VScale(toDesired, 1.0f / desiredDistance);
            const ObstacleHit hit = NearestObstacle(
                pivotPosition, direction, desiredDistance,
                obstacleCapsules_);
            const float allowedDistance =
                AllowedDistance(hit, desiredDistance);
            // 寄せ距離は方向ごとの量なので、旋回で向きが大きく変わったら
            // 前の障害物の距離を引きずらない。引きずると新しい向きでも
            // 急に寄ったり戻ったりして、障害物の角で荒ぶる。
            const bool directionChanged =
                hasCollisionDirection_ &&
                VDot(direction, collisionDirection_) < 0.86f;
            if (collisionLimit_ < 0.0f ||
                !std::isfinite(collisionLimit_) || directionChanged) {
                collisionLimit_ = allowedDistance;
            } else if (allowedDistance < collisionLimit_ - 0.08f) {
                // 壁へ近づくときは速めに、ただし一瞬では切り替えない。
                // 敵は動くため、寄せを遅くして相手の移動に振り回され
                // ないようにする。
                const float approachRate = hit.isEnemy ? 8.0f : 18.0f;
                const float approachSpeed = hit.isEnemy ? 6.0f : 20.0f;
                const float step =
                    (collisionLimit_ - allowedDistance) *
                    (1.0f - std::exp(-approachRate * deltaTime));
                collisionLimit_ -=
                    std::min(step, approachSpeed * deltaTime + 0.001f);
                collisionLimit_ =
                    std::max(collisionLimit_, allowedDistance);
            } else if (allowedDistance >
                       collisionLimit_ + (hit.isEnemy ? 0.35f : 0.15f)) {
                // 離れたらゆっくり戻す。不感帯で境界付近の往復を止める。
                // 敵相手では不感帯を広くし、囲まれた状態で寄せと戻しが
                // 交互に効いて跳ねるのを防ぐ。
                // 障害物が無くなった場合は少し速く戻し、構え解除や
                // 旋回で距離が戻るまで長く待たせない。
                const float releaseRate =
                    hit.distance >= 0.0f ? (hit.isEnemy ? 3.0f : 5.0f)
                                          : 9.0f;
                const float releaseSpeed = hit.isEnemy ? 4.0f : 12.0f;
                const float step =
                    (allowedDistance - collisionLimit_) *
                    (1.0f - std::exp(-releaseRate * deltaTime));
                collisionLimit_ +=
                    std::min(step, releaseSpeed * deltaTime + 0.001f);
                collisionLimit_ =
                    std::min(collisionLimit_, allowedDistance);
            }
            collisionDirection_ = direction;
            hasCollisionDirection_ = true;
            collisionLimit_ = std::clamp(collisionLimit_, 0.55f,
                                         desiredDistance);
            if (desiredDistance > collisionLimit_) {
                desiredPosition = VAdd(
                    pivotPosition, VScale(direction, collisionLimit_));
            }
        }
    }

    // 目標位置が地面に近すぎる場合は、距離を保ったまま持ち上げる。
    {
        const float playerHeight = playerPosition.y;
        const float desiredHeight = desiredPosition.y;

        if (desiredHeight < playerHeight + minimumHeightAbovePlayer) {
            const VECTOR currentDirection = VSub(position_, playerPosition);
            const VECTOR desiredDirection = VSub(desiredPosition, playerPosition);
            const float currentDistance = VSize(currentDirection);
            const float desiredDistance = VSize(desiredDirection);
            if (desiredDistance < currentDistance && currentDistance > 0.0001f && desiredDistance > 0.0001f) {
                const VECTOR desiredDirectionNormalized = VScale(desiredDirection, 1.0f / desiredDistance);
                desiredPosition = VAdd(playerPosition, VScale(desiredDirectionNormalized, currentDistance));
                const float adjustedDesiredHeight = desiredPosition.y;
                if (adjustedDesiredHeight < playerHeight + minimumHeightAbovePlayer) {
                    const float push = (playerHeight + minimumHeightAbovePlayer) - adjustedDesiredHeight;
                    desiredPosition.y += push;
                }
            }
        }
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
            const float kMaximumCameraSpeed =
                isConstrained ? 5.0f
                              : (aimRate > 0.001f ? 16.0f : 35.0f);
            if (speed > kMaximumCameraSpeed) {
                velocity_ =
                    VScale(velocity_, kMaximumCameraSpeed / speed);
            }
            position_ = VAdd(position_, VScale(velocity_, stepTime));
        }
    }
    {
        // 積分後の最終防衛。壁を越えていたら手前へ戻し、壁方向の
        // 速度を消す。これをしないとばねが壁の向こうを狙い続けて
        // 速度が溜まり、ガクガクと暴走の原因になる。
        const VECTOR toCamera = VSub(position_, pivotPosition);
        const float cameraDistance = VSize(toCamera);
        if (cameraDistance > 0.0001f) {
            const VECTOR direction =
                VScale(toCamera, 1.0f / cameraDistance);
            const ObstacleHit hit = NearestObstacle(
                pivotPosition, direction, cameraDistance,
                obstacleCapsules_);
            if (hit.distance >= 0.0f) {
                const float safeDistance =
                    AllowedDistance(hit, cameraDistance);
                if (safeDistance < cameraDistance) {
                    // 壁も即時スナップしない。障害物の角では衝突距離が
                    // フレームごとに切り替わるため、即時補正だと位置が
                    // 往復して荒ぶる。壁は速め、敵は遅めの速度上限で寄せる。
                    const float correctionSpeed = hit.isEnemy ? 6.0f : 18.0f;
                    const float correctedDistance = std::max(
                        safeDistance,
                        cameraDistance -
                            (correctionSpeed * deltaTime + 0.001f));
                    position_ = VAdd(
                        pivotPosition,
                        VScale(direction, correctedDistance));
                    const float velocityAlongWall =
                        VDot(velocity_, direction);
                    if (velocityAlongWall > 0.0f) {
                        velocity_ = VSub(
                            velocity_,
                            VScale(direction, velocityAlongWall));
                    }
                    velocity_ = VScale(velocity_, 0.85f);
                }
            }
        }
        // 足場へのめり込みは速度上限付きで持ち上げる。
        const float floorHeight =
            Arena::SupportHeight(position_.x, position_.z, position_.y) +
            0.45f;
        if (position_.y < floorHeight) {
            const float lift = std::min(
                floorHeight - position_.y,
                8.0f * deltaTime + 0.001f);
            position_.y += lift;
            if (velocity_.y < 0.0f) {
                velocity_.y = 0.0f;
            }
        }
    }

    // ばねで地面へめり込んだ場合は押し戻し、真上付近では固定する。

    const float cameraHeight = position_.y;
    if (cameraHeight < kMinimumHeightAboveGround) {
        const float desiredHeightAboveGround = kMinimumHeightAboveGround;
        const float heightDifference = desiredHeightAboveGround - cameraHeight;
        const float blendRate = 1.0f - std::pow(0.001f, deltaTime);
        position_.y += heightDifference * blendRate;

        const float playerHeightAboveGround = playerPosition.y;
        const VECTOR playerOnPlane = VGet(playerPosition.x, 0.0f, playerPosition.z);

        float currentCameraHeight = position_.y;
        if (currentCameraHeight < kMinimumHeightAboveGround) {
            const float pushUp = kMinimumHeightAboveGround - currentCameraHeight;
            position_ = VAdd(position_, VGet(0.0f, pushUp, 0.0f));
            currentCameraHeight = kMinimumHeightAboveGround;
            float normalVelocity = velocity_.y;
            if (normalVelocity < 0.0f) {
                velocity_ = VSub(velocity_, VGet(0.0f, normalVelocity * 0.6f, 0.0f));
            }
        }

        VECTOR cameraOnPlane = VGet(position_.x, 0.0f, position_.z);
        VECTOR planeDirection = VSub(playerOnPlane, cameraOnPlane);
        const float planeDistance = VSize(planeDirection);

        if (planeDistance > 0.001f) {
            const VECTOR planeDirectionNormalized = VScale(planeDirection, 1.0f / planeDistance);
            const float kMaxSlideSpeed = 1.6f;
            const float desiredSpeed =
                std::clamp(planeDistance * 0.5f, 0.02f, kMaxSlideSpeed);

            const VECTOR desiredPlaneVelocity = VScale(planeDirectionNormalized, desiredSpeed);
            float velocityAlongNormal = velocity_.y;
            VECTOR planeVelocity = VSub(velocity_, VGet(0.0f, velocityAlongNormal, 0.0f));

            const float kVelocityBlendRate = 0.12f;
            planeVelocity.x = planeVelocity.x * (1.0f - kVelocityBlendRate) + desiredPlaneVelocity.x * kVelocityBlendRate;
            planeVelocity.y = planeVelocity.y * (1.0f - kVelocityBlendRate) + desiredPlaneVelocity.y * kVelocityBlendRate;
            planeVelocity.z = planeVelocity.z * (1.0f - kVelocityBlendRate) + desiredPlaneVelocity.z * kVelocityBlendRate;

            const float planeSpeed = VSize(planeVelocity);
            if (planeSpeed > kMaxSlideSpeed) {
                planeVelocity = VScale(planeVelocity, kMaxSlideSpeed / planeSpeed);
            }

            velocity_ = VAdd(VGet(0.0f, velocityAlongNormal, 0.0f), planeVelocity);
            position_ = VAdd(position_, VScale(planeVelocity, deltaTime));

            currentCameraHeight = position_.y;
            if (currentCameraHeight < kMinimumHeightAboveGround) {
                position_ = VAdd(position_, VGet(0.0f, kMinimumHeightAboveGround - currentCameraHeight, 0.0f));
                const float normalVelocityAfterSlide = velocity_.y;
                if (normalVelocityAfterSlide < 0.0f) {
                    velocity_ = VSub(
                        velocity_, VGet(0.0f, normalVelocityAfterSlide * 0.5f, 0.0f));
                }
            }
        } else {
            float velocityAlongNormal = velocity_.y;
            VECTOR planeVelocity = VSub(velocity_, VGet(0.0f, velocityAlongNormal, 0.0f));
            planeVelocity = VScale(planeVelocity, 0.2f);
            velocity_ = VAdd(VGet(0.0f, velocityAlongNormal, 0.0f), planeVelocity);
            position_.x = playerOnPlane.x;
            position_.z = playerOnPlane.z;
        }

        velocity_.x *= 0.6f;
        velocity_.y *= 0.25f;
        velocity_.z *= 0.6f;

        currentCameraHeight = position_.y;
        cameraOnPlane = VGet(position_.x, 0.0f, position_.z);
        VECTOR planeDifference = VSub(cameraOnPlane, playerOnPlane);
        const float planeDifferenceDistance = VSize(planeDifference);

        const float kSnapThreshold = 0.3f;

        if (planeDifferenceDistance < kSnapThreshold) {
            const float targetHeight = playerHeightAboveGround + minimumHeightAbovePlayer;
            position_ = VAdd(playerOnPlane, VGet(0.0f, targetHeight, 0.0f));

            const float finalCameraHeight = position_.y;
            if (finalCameraHeight < kMinimumHeightAboveGround) {
                position_ = VAdd(position_, VGet(0.0f, kMinimumHeightAboveGround - finalCameraHeight, 0.0f));
            }

            velocity_.x *= 0.05f;
            velocity_.y *= 0.01f;
            velocity_.z *= 0.05f;

            targetPosition_ = playerPosition;
            isFrozenAbovePlayer_ = true;
        } else {
            velocity_.x *= 0.8f;
            velocity_.y *= 0.5f;
            velocity_.z *= 0.8f;

            targetPosition_ = VAdd(playerPosition, VGet(0.0f, 1.35f, 0.0f));
            isFrozenAbovePlayer_ = false;
        }
    }

    const VECTOR playerToCamera = VSub(position_, playerPosition);
    const float heightAbovePlayer = playerToCamera.y;
    const VECTOR horizontalOffset = VSub(playerToCamera, VGet(0.0f, heightAbovePlayer, 0.0f));
    const float horizontalDistance = VSize(horizontalOffset);
    const float kCloseThreshold = 0.7f;

    const float playerHeight = playerPosition.y;
    if (horizontalDistance < kCloseThreshold) {
        if (cameraHeight < (playerHeight + minimumHeightAbovePlayer)) {
            const float targetHeight = playerHeight + minimumHeightAbovePlayer;
            const float push = targetHeight - cameraHeight;
            const float pushBlendRate = 1.0f - std::pow(0.001f, deltaTime);
            position_.y += push * pushBlendRate;
            velocity_.y *= 0.2f;

            const float nudge = (kCloseThreshold - horizontalDistance) * 0.5f;
            if (horizontalDistance > 0.0001f) {
                position_.x += (horizontalOffset.x / horizontalDistance) * -nudge;
                position_.y += (horizontalOffset.y / horizontalDistance) * -nudge;
                position_.z += (horizontalOffset.z / horizontalDistance) * -nudge;
            } else {
                position_ = VAdd(position_, VGet(0.01f, 0.01f, 0.01f));
            }
            targetPosition_ = VAdd(playerPosition, VGet(0.0f, 1.35f, 0.0f));
        }
    }

    if (isFrozenAbovePlayer_) {
        if (VSize(velocity_) < 0.01f) {
            velocity_.x = velocity_.y = velocity_.z = 0.0f;
        } else {
            velocity_.x *= 0.05f;
            velocity_.y *= 0.02f;
            velocity_.z *= 0.05f;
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
            smoothedCoinZoomRate_);
    const float fieldOfViewBlendRate = 1.0f - std::pow(0.001f, deltaTime);
    fieldOfView_ += (targetFieldOfView - fieldOfView_) * fieldOfViewBlendRate;
    SetupCamera_Perspective(fieldOfView_);
    // 壁判定はピボット基準で積分前後に済ませてある。注視点を起点に
    // すると構え時に前方12mから測ることになり跳ねるため、ここでは
    // 行わない。
    // 揺れはばねの状態へ混ぜず、描画位置へだけ短時間加える。
    VECTOR drawPosition = position_;
    if (shakeTimer_ > 0.0f && shakeDuration_ > 0.0f) {
        const float decay = shakeTimer_ / shakeDuration_;
        const float phase = shakeTimer_ * 95.0f;
        const float amplitude = shakeAmount_ * decay;
        drawPosition.x += std::sin(phase) * amplitude;
        drawPosition.y += std::cos(phase * 1.31f) * amplitude * 0.7f;
        shakeTimer_ = std::max(0.0f, shakeTimer_ - deltaTime);
        if (shakeTimer_ <= 0.0f) {
            shakeAmount_ = 0.0f;
        }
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
    SetupCamera_Perspective(fieldOfView_);
    SetCameraPositionAndTarget_UpVecY(drawPosition_, targetPosition_);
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
    position_ = position;
    drawPosition_ = position;
    targetPosition_ = target;
    const VECTOR forward = VSub(target, position);
    const float length =
        std::sqrt(forward.x * forward.x + forward.z * forward.z);
    if (length > 0.0001f) {
        lastForwardXZ_ = VGet(forward.x / length, 0.0f, forward.z / length);
    }
}
