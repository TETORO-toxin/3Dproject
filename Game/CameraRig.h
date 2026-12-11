/// @file CameraRig.h
/// @brief 自由視点・ロックオン・肩越し照準の3モードを持つカメラ。

#pragma once

#include "DxLib.h"

struct InputState;

/// @brief プレイヤーを追うカメラ。
/// @details 通常はマウス／右スティックのオービット、ロックオン中は
///          対象を捉える肩越し、コイン保持中は固定右肩越しへ切り替わる。
///          目標位置へばねで追従し、地面へのめり込みを避ける。
class CameraRig {
public:
    CameraRig() = default;

    /// @brief 戦闘開始時の初期視点（敵のいる+Z方向）へ戻す。
    void ResetForBattle();

    /// @brief カメラ位置と注視点を更新し、DxLibへ反映する。
    /// @param playerPosition プレイヤーの位置。
    /// @param targetPosition 注視対象（ロックオン対象やコイン候補）の位置。
    /// @param isTrackingTarget 対象を追跡するモードか。
    /// @param isShoulderAim コイン保持中の固定右肩越しモードか。
    /// @param input このフレームの入力状態。ポーリングは呼び出し側で1回だけ行う。
    /// @param deltaTime 実時間の経過秒。
    void Update(const VECTOR& playerPosition,
                const VECTOR& targetPosition,
                bool isTrackingTarget,
                bool isShoulderAim,
                const InputState& input,
                float deltaTime);

    /// @brief カメラの前方をXZ平面へ投影して正規化したベクトル。
    VECTOR GetForwardXZ() const;

    /// @brief カメラ位置。
    VECTOR GetPosition() const { return position_; }

    /// @brief 注視点へ向かうベクトル（正規化しない）。
    VECTOR GetForwardVector() const { return VSub(targetPosition_, position_); }

private:
    VECTOR position_ = VGet(0.0f, 4.1f, -11.0f);
    VECTOR velocity_ = VGet(0.0f, 0.0f, 0.0f);
    VECTOR targetPosition_ = VGet(0.0f, 1.6f, 0.0f);
    VECTOR lastForwardXZ_ = VGet(0.0f, 0.0f, 1.0f);

    // オービット状態。yaw=πでカメラが-Z側に置かれ、+Z方向を向く。
    float yaw_ = DX_PI_F;
    float pitch_ = 0.22f;
    bool hasMouseCenter_ = false;

    // 真上に固定された状態では入力とばねを止め、視点の暴れを防ぐ。
    bool isFrozenAbovePlayer_ = false;
    bool wasTrackingTarget_ = false;
    float fieldOfView_ = 0.96f;
};
