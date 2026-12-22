/// @file CameraRig.h
/// @brief 自由視点とロックオン追跡の2モードを持つカメラ。

#pragma once

#include "DxLib.h"

#include <vector>

class TuningConfig;
struct InputState;

/// @brief 構えカメラへ渡す、モデル由来の肩アンカー。
struct AimCameraFrame {
    float blend = 0.0f; ///< 0=通常、1=肩越し構え。
    VECTOR anchor = VGet(0.0f, 1.45f, 0.0f);
    float sideOffset = 0.85f;
    float coinZoomRate = 0.0f; ///< 空中コインの広がり。画角と距離を広げる。
};

/// @brief カメラが敵の内側へ入ったときの押し出しに使う敵カプセル。
/// @details カメラ距離の上限は壁・柱の専用判定だけで決め、敵は
///          距離を跳ばせない。押し出しも縮めた半径で行う。
struct CameraObstacleCapsule {
    VECTOR bottom = VGet(0.0f, 0.0f, 0.0f);
    VECTOR top = VGet(0.0f, 1.0f, 0.0f);
    float radius = 0.45f;
};

/// @brief プレイヤーを追うカメラ。
/// @details 通常はマウス／右スティックのオービットで、コインや敵を
///          自由に狙える。ロックオン中は対象を捉える追跡へ切り替わる。
///          目標位置へばねで追従し、地面へのめり込みを避ける。
class CameraRig {
public:
    CameraRig() = default;

    /// @brief 外部設定を借用する。数値は実行中に更新される。
    void SetTuningConfig(const TuningConfig* tuningConfig)
    {
        tuningConfig_ = tuningConfig;
    }

    /// @brief 戦闘開始時の初期視点（敵のいる+Z方向）へ戻す。
    void ResetForBattle();

    /// @brief カメラ位置と注視点を更新し、DxLibへ反映する。
    /// @param playerPosition プレイヤーの位置。
    /// @param targetPosition 注視対象（ロックオン対象やコイン候補）の位置。
    /// @param isTrackingTarget 対象を追跡するモードか。
    /// @param input このフレームの入力状態。ポーリングは呼び出し側で1回だけ行う。
    /// @param deltaTime 実時間の経過秒。
    void Update(const VECTOR& playerPosition,
                const VECTOR& targetPosition,
                bool isTrackingTarget,
                const InputState& input,
                float deltaTime,
                const AimCameraFrame& aimFrame = AimCameraFrame{});

    /// @brief 現在のカメラ設定をDxLibへ反映し直す。
    /// @details SetDrawScreen はカメラ設定をリセットするため、描画先を
    ///          切り替えた後に投影（敵HUD・コインマーカー等）を行う場合は
    ///          先にこれを呼ぶこと。
    void ApplyCamera() const;

    /// @brief プレビュー用にカメラ位置と注視点を直接指定する。
    /// @details 移動方向の基準（GetForwardXZ）も合わせて更新する。
    void SetOrbitView(const VECTOR& position, const VECTOR& target);

    /// @brief カメラの前方をXZ平面へ投影して正規化したベクトル。
    VECTOR GetForwardXZ() const;

    /// @brief カメラ位置。
    VECTOR GetPosition() const { return position_; }

    /// @brief 揺れ込みの描画位置。近接フェードの判定に使う。
    VECTOR GetDrawPosition() const { return drawPosition_; }

    /// @brief 注視点へ向かうベクトル（正規化しない）。
    VECTOR GetForwardVector() const { return VSub(targetPosition_, position_); }

    /// @brief 照準方向（カメラ位置から注視点への単位ベクトル）。
    VECTOR GetAimDirection() const;

    /// @brief 射撃や命中時の小さな画面揺れを加える。
    /// @param amount 揺れの強さ。0.1前後を想定する。
    /// @param durationSeconds 揺れが収まるまでの時間。強い命中ほど少し長くする。
    void AddShake(float amount, float durationSeconds = 0.16f);

    /// @brief 画角を一瞬だけ押し込み、ばねで戻す。
    /// @param amount 画角の変化量（ラジアン）。正で引き、負で寄りになる。
    /// @details 位置や照準は動かさないため、狙いを崩さず命中感だけを足せる。
    void AddFovPunch(float amount);

    /// @brief ダッシュの入り具合（0〜1）。画角を少し広げて速度感を出す。
    void SetDashRate(float rate) { dashRate_ = rate; }

    /// @brief 射撃反動で照準を跳ね上げる。時間で元の向きへ戻る。
    void AddRecoil(float amount);

    float GetFieldOfView() const { return fieldOfView_; }

    /// @brief 次の更新で使う敵カプセル一覧を渡す。毎フレーム差し替える。
    /// @details 距離の上限には使わず、内側へ入ったときの押し出しだけに使う。
    void SetObstacleCapsules(
        const std::vector<CameraObstacleCapsule>& capsules)
    {
        obstacleCapsules_ = capsules;
    }

    /// @brief プレイヤーカプセルの実寸を渡す。カメラのめり込み回避に使う。
    void SetPlayerCapsule(float radius, float height)
    {
        playerCapsuleRadius_ = radius;
        playerCapsuleHeight_ = height;
    }

private:
    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。所有者はSceneManager。
    VECTOR position_ = VGet(0.0f, 3.4f, -9.5f);
    VECTOR velocity_ = VGet(0.0f, 0.0f, 0.0f);
    VECTOR targetPosition_ = VGet(0.0f, 1.35f, 0.0f);
    VECTOR drawPosition_ = VGet(0.0f, 3.4f, -9.5f); ///< 揺れ込みの描画位置。
    VECTOR lastForwardXZ_ = VGet(0.0f, 0.0f, 1.0f);

    // オービット状態。yaw=πでカメラが-Z側に置かれ、+Z方向を向く。
    float yaw_ = DX_PI_F;
    float pitch_ = 0.12f;
    bool hasMouseCenter_ = false;

    bool wasTrackingTarget_ = false;
    float fieldOfView_ = 1.08f;
    float shakeTimer_ = 0.0f;
    float shakeDuration_ = 0.0f;
    float shakeAmount_ = 0.0f;
    float shakePhaseSeed_ = 0.0f; ///< 揺れごとに位相をずらし、同じ振動にしない。
    VECTOR drawTargetPosition_ = VGet(0.0f, 1.35f, 0.0f); ///< 揺れ込みの注視点。
    float fovPunch_ = 0.0f;       ///< 命中時の画角の押し込み量（ラジアン）。
    float fovPunchVelocity_ = 0.0f;
    float dashRate_ = 0.0f; ///< ダッシュ中の画角拡張率。
    float recoilOffset_ = 0.0f;
    float recoilVelocity_ = 0.0f;

    // 壁際の寄せ・戻しを滑らかにするための状態。距離上限は急に
    // 切り替えず、速度上限とヒステリシスで往復を止める。
    float collisionLimit_ = -1.0f;
    VECTOR collisionDirection_ = VGet(0.0f, 0.0f, 1.0f); ///< 寄せを決めた方向。
    bool hasCollisionDirection_ = false;
    /// 寄せた直後は戻しを止める残り時間。障害物の角でレイが
    /// 外れた瞬間に戻し始めると、寄せと戻しが往復して暴れる。
    float collisionHoldTimer_ = 0.0f;
    /// 目標位置の下限高さの平滑値。台やスロープの縁を横切ると
    /// 下限が段差状に跳ぶため、上がる時は速く下がる時は遅く追う。
    float smoothedDesiredFloorY_ = 0.0f;
    bool hasSmoothedDesiredFloor_ = false;
    /// プレイヤーモデル内へ入った状態が続いたフレーム数。1フレーム
    /// だけの侵入で逃がし先へ跳ばすと、ばねと往復して暴れる。
    int escapePersistFrames_ = 0;
    float lockOnSideSign_ = 1.0f;
    float lockOnSideOffset_ = 0.0f;
    bool hasLockOnSideOffset_ = false;
    float smoothedAimAnchorHeight_ = 1.45f;
    float smoothedAimSideOffset_ = 0.85f;
    bool hasSmoothedAim_ = false;
    float smoothedCoinZoomRate_ = 0.0f;
    std::vector<CameraObstacleCapsule> obstacleCapsules_;
    float playerCapsuleRadius_ = 0.45f;
    float playerCapsuleHeight_ = 1.85f;
};
