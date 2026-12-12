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
    SetCameraNearFar(0.1f, 1200.0f);
    const CameraTuning tuning = tuningConfig_ != nullptr
                                    ? tuningConfig_->GetValues().camera
                                    : CameraTuning{};

    VECTOR desiredPosition;
    const float aimBlend = std::clamp(aimFrame.blend, 0.0f, 1.0f);
    const float aimRate = aimBlend * aimBlend * (3.0f - 2.0f * aimBlend);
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

        // 対象に近い側の肩を選ぶ。
        const VECTOR playerToTargetXZ = VGet(targetPosition.x - playerPosition.x, 0.0f, targetPosition.z - playerPosition.z);
        const float sideBias = VDot(playerToTargetXZ, rightXZ);
        const VECTOR shoulderDirection = VScale(rightXZ, sideBias >= 0.0f ? 1.0f : -1.0f);

        // 対象が遠いほど引き、プレイヤーと対象が同時に入る距離に置く。
        const float targetDistance = VSize(playerToTargetXZ);
        const float backDistance = std::clamp(
            6.0f + targetDistance * 0.14f, tuning.lockOnMinimumDistance,
            tuning.lockOnMaximumDistance);
        const VECTOR cameraOffset =
            VAdd(VScale(forwardXZ, -backDistance),
                 VAdd(VScale(shoulderDirection, tuning.lockOnSideOffset),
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
        const VECTOR anchor = aimFrame.anchor;
        const VECTOR aimDesired = VAdd(
            VSub(anchor, VScale(aimForward, tuning.aimDistance)),
            VScale(aimRight, aimFrame.sideOffset));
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

    const float stiffness =
        isTrackingTarget ? kLockOnSpringStiffness : kSpringStiffness;
    const float damping =
        isTrackingTarget ? kLockOnSpringDamping : kSpringDamping;
    const VECTOR displacement = VSub(position_, desiredPosition);
    const VECTOR springForce = VScale(displacement, -stiffness);
    const VECTOR dampingForce = VScale(velocity_, -damping);
    const VECTOR acceleration = VAdd(springForce, dampingForce);

    velocity_ = VAdd(velocity_, VScale(acceleration, deltaTime));
    position_ = VAdd(position_, VScale(velocity_, deltaTime));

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
        (tuning.aimFieldOfViewDegrees - baseFieldOfViewDegrees) * aimRate);
    const float fieldOfViewBlendRate = 1.0f - std::pow(0.001f, deltaTime);
    fieldOfView_ += (targetFieldOfView - fieldOfView_) * fieldOfViewBlendRate;
    SetupCamera_Perspective(fieldOfView_);
    // 境界壁や柱へ大きくめり込まないよう、注視点との間で寄せる。
    Arena::ResolveCameraCollision(position_, targetPosition_);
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
    SetCameraPositionAndTarget_UpVecY(drawPosition, targetPosition_);

    VECTOR forward = VSub(targetPosition_, position_);
    forward.y = 0.0f;
    const float forwardLength = std::sqrt(forward.x * forward.x + forward.z * forward.z);
    if (forwardLength > 0.0001f) {
        lastForwardXZ_ = VGet(forward.x / forwardLength, 0.0f, forward.z / forwardLength);
    }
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
    targetPosition_ = target;
    const VECTOR forward = VSub(target, position);
    const float length =
        std::sqrt(forward.x * forward.x + forward.z * forward.z);
    if (length > 0.0001f) {
        lastForwardXZ_ = VGet(forward.x / length, 0.0f, forward.z / length);
    }
}
