#pragma once
#include "DxLib.h"

class CameraRig
{
public:
    CameraRig();
    void Update(); // default
    void Update(const VECTOR& playerPos, const VECTOR& targetPos, bool lockedOn);
    void Update(const VECTOR& playerPos, const VECTOR& targetPos, bool lockedOn, float dt, bool shoulderAim = false);
    void SetTarget(float x, float y, float z);
    void SetGroundPlane(const VECTOR& point, const VECTOR& normal);
    void ResetForBattle();

    // カメラの前方向を XZ 平面へ投影して正規化したベクトルを返す。
    VECTOR GetForwardXZ() const;

    // カメラ位置とフルフォワードベクトルの取得（ヘルパー）
    VECTOR GetCameraPosition() const;
    VECTOR GetForward() const;

private:
    VECTOR camPos_{0.0f, 4.1f, -11.0f};
    VECTOR camVel_{0.0f, 0.0f, 0.0f};
    VECTOR target_{0.0f, 1.6f, 0.0f};

    // ground represented as a point on the plane and a unit normal
    VECTOR groundPoint_{0.0f, 0.0f, 0.0f};
    VECTOR groundNormal_{0.0f, 1.0f, 0.0f};

    // spring params
    float springStiffness_ = 55.0f;
    float springDamping_ = 15.0f; // near critical damping: 2*sqrt(55) ~= 14.8

    // orbit state
    float yaw_ = 3.14159265f; // orbit offset is behind the view: yaw=pi faces +Z (the enemies)
    float pitch_ = 0.22f; // radians (slightly looking down)
    int prevMouseX_ = -1;
    int prevMouseY_ = -1;

    // tuning
    float controllerYawSpeed_ = 2.2f; // rad/s at full stick
    float controllerPitchSpeed_ = 1.7f;
    float mouseSensitivity_ = 0.0022f; // rad per pixel
    float orbitRadius_ = 11.5f;

    // If true, camera is snapped directly above the player and should not be moved by inputs or springs.
    bool frozenAbove_ = false;
    bool wasLockedOn_ = false;
    float fov_ = 0.96f; // radians, narrowed while aiming the coin

    // カメラの前方XZ平面ベクトル（正規化済み）
    VECTOR lastForwardXZ_{0.0f, 0.0f, 1.0f};
};
