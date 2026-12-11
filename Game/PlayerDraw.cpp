/// @file PlayerDraw.cpp
/// @brief プレイヤーモデル、コイン、反射弾道の描画。

#include "Player.h"

#include <algorithm>
#include <cmath>

#include "CameraRig.h"

namespace {

constexpr float kModelScale = 0.04f;

/// @brief カメラとの距離からモデルの不透明度を求める。
/// @details カメラがモデル内部へ入り込むと画面が塞がるため、
///          近距離ではフェードして視界を確保する。
int CalculateDrawAlpha(const VECTOR& playerPosition, const CameraRig* camera)
{
    if (camera == nullptr) {
        return 255;
    }
    const VECTOR cameraPosition = camera->GetPosition();
    const float offsetX = cameraPosition.x - playerPosition.x;
    const float offsetY = cameraPosition.y - playerPosition.y;
    const float offsetZ = cameraPosition.z - playerPosition.z;

    constexpr float kHalfWidth = 0.6f * kModelScale;
    constexpr float kHeight = 1.6f * kModelScale;
    const bool isInsideModel = std::abs(offsetX) <= kHalfWidth * 0.9f &&
                               std::abs(offsetZ) <= kHalfWidth * 0.9f &&
                               offsetY >= 0.0f && offsetY <= kHeight * 1.05f;
    if (isInsideModel) {
        return 0;
    }

    const float distance = VSize(VSub(cameraPosition, playerPosition));
    constexpr float kFadeStartDistance = 2.0f;
    constexpr float kFadeEndDistance = 0.6f;
    if (distance >= kFadeStartDistance) {
        return 255;
    }
    const float ratio = std::clamp(
        (distance - kFadeEndDistance) / (kFadeStartDistance - kFadeEndDistance),
        0.0f, 1.0f);
    return static_cast<int>(255.0f * ratio + 0.5f);
}

/// @brief モデルが無い場合の代替表示として箱を描く。
void DrawPlaceholder(const VECTOR& position)
{
    constexpr float kHalfWidth = 0.6f * kModelScale;
    constexpr float kHeight = 1.6f * kModelScale;
    VECTOR corners[8];
    corners[0] = VAdd(position, VGet(-kHalfWidth, 0.0f, -kHalfWidth));
    corners[1] = VAdd(position, VGet(kHalfWidth, 0.0f, -kHalfWidth));
    corners[2] = VAdd(position, VGet(kHalfWidth, 0.0f, kHalfWidth));
    corners[3] = VAdd(position, VGet(-kHalfWidth, 0.0f, kHalfWidth));
    corners[4] = VAdd(position, VGet(-kHalfWidth, kHeight, -kHalfWidth));
    corners[5] = VAdd(position, VGet(kHalfWidth, kHeight, -kHalfWidth));
    corners[6] = VAdd(position, VGet(kHalfWidth, kHeight, kHalfWidth));
    corners[7] = VAdd(position, VGet(-kHalfWidth, kHeight, kHalfWidth));

    VECTOR screenCorners[8];
    for (int i = 0; i < 8; ++i) {
        screenCorners[i] = ConvWorldPosToScreenPos(corners[i]);
    }
    constexpr int kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0},
                                   {4, 5}, {5, 6}, {6, 7}, {7, 4},
                                   {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    const unsigned int color = GetColor(255, 255, 255);
    for (const auto& edge : kEdges) {
        const VECTOR& from = screenCorners[edge[0]];
        const VECTOR& to = screenCorners[edge[1]];
        if (from.z > 0.0f && to.z > 0.0f) {
            DrawLine(static_cast<int>(from.x), static_cast<int>(from.y),
                     static_cast<int>(to.x), static_cast<int>(to.y), color);
        }
    }
}

} // namespace

void Player::Draw() const
{
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, CalculateDrawAlpha(position_, camera_));
    if (baseModelHandle_ != -1) {
        MV1SetPosition(baseModelHandle_, position_);
        MV1SetScale(baseModelHandle_, VGet(kModelScale, kModelScale, kModelScale));
        // モデルの正面がヨー角と180度ずれているためπを足す。
        MV1SetRotationXYZ(baseModelHandle_, VGet(0.0f, currentYaw_ + DX_PI_F, 0.0f));
        MV1DrawModel(baseModelHandle_);
    } else {
        DrawPlaceholder(position_);
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void Player::DrawCoinThrow() const
{
    if (!isCoinAlive_) {
        return;
    }
    if (reflectCandidate_ != nullptr) {
        // 離すと当たる相手を線で示す。ジャスト中は色で知らせる。
        const unsigned int guideColor =
            IsJustWindow() ? GetColor(0, 255, 255) : GetColor(255, 220, 90);
        DrawLine3D(coinPosition_, reflectCandidatePosition_, guideColor);
        DrawSphere3D(reflectCandidatePosition_, 0.32f, 12, guideColor, guideColor, FALSE);
    }
    if (IsJustWindow()) {
        DrawSphere3D(coinPosition_, 0.38f, 16, GetColor(180, 255, 255),
                     GetColor(0, 220, 255), TRUE);
        DrawSphere3D(coinPosition_, 0.52f, 16, GetColor(0, 255, 255),
                     GetColor(0, 180, 255), FALSE);
    } else {
        DrawSphere3D(coinPosition_, 0.25f, 16, GetColor(255, 210, 80),
                     GetColor(255, 180, 20), TRUE);
    }
}

void Player::DrawReflectTrajectory() const
{
    if (!isReflectShotVisible_ || reflectDrawTimer_ <= 0.0f) {
        return;
    }
    VECTOR muzzlePosition = VAdd(position_, VGet(0.0f, 1.4f, 0.0f));
    muzzlePosition = VAdd(muzzlePosition, VScale(GetCameraForwardXZ(), 1.5f));

    const unsigned int hitColor =
        wasLastHitJust_ ? GetColor(0, 255, 255) : GetColor(0, 255, 120);
    DrawLine3D(muzzlePosition, coinPosition_, GetColor(255, 220, 90));
    DrawLine3D(coinPosition_, reflectTargetPosition_,
               didReflectHit_ ? hitColor : GetColor(255, 90, 90));
    DrawSphere3D(reflectTargetPosition_, 0.18f, 10,
                 didReflectHit_ ? hitColor : GetColor(255, 120, 120),
                 didReflectHit_ ? GetColor(40, 180, 90) : GetColor(180, 60, 60), TRUE);
}
