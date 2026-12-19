/// @file Input.h
/// @brief キーボード・マウス・ゲームパッドを意味のある操作へ変換する。

#pragma once

#include <string>

/// @brief 接続されているゲームパッドの種類。
enum class PadKind {
    None,        ///< 未接続。
    Xbox,        ///< XInput（Xboxコントローラー等）。
    PlayStation, ///< DirectInput（DualSense／DualShock等）。
};

/// @brief 最後に使われた入力デバイス。カーソル表示の判定に使う。
enum class LastInputDevice {
    Mouse,      ///< マウス（初期状態もこれ。カーソルを表示する）。
    Keyboard,   ///< キーボード（カーソルを表示する）。
    Controller, ///< コントローラー（カーソルを隠す）。
};

/// @brief 1フレーム分の入力状態。
/// @details 押下エッジ（*Pressed）はポーリングした瞬間に確定するため、
///          同じフレーム内ではこの構造体を全消費者で共有する。
///          消費者ごとに再ポーリングするとエッジが二重消費される。
struct InputState {
    /// @brief 移動入力。右が正、-1.0〜1.0。
    float moveX = 0.0f;
    /// @brief 移動入力。前進が負、-1.0〜1.0（パッドの上方向に合わせた符号）。
    float moveY = 0.0f;

    /// @brief 右スティックの水平入力。右が正、-1.0〜1.0。
    float cameraStickX = 0.0f;
    /// @brief 右スティックの垂直入力。上が正、-1.0〜1.0。
    float cameraStickY = 0.0f;
    /// @brief 右スティックが実際に倒されているか。
    bool isCameraStickActive = false;

    /// @brief 構え入力が押されているか（右クリック／LT）。
    bool isAimHeld = false;
    /// @brief 射撃入力が押されているか。射撃は押した瞬間だけ発生する。
    bool isShootHeld = false;
    /// @brief 射撃入力がこのフレームで押されたか。
    bool isShootPressed = false;
    /// @brief コイン投げ入力がこのフレームで押されたか。
    bool isCoinThrowPressed = false;
    /// @brief コイン投げ入力が押されているか。長押しで置きコインになる。
    bool isCoinThrowHeld = false;
    /// @brief リロード入力がこのフレームで押されたか。
    bool isReloadPressed = false;
    /// @brief コイン専用アクティブリロード入力がこのフレームで押されたか。
    bool isCoinReloadPressed = false;

    /// @brief ジャンプ入力が押されているか。
    bool isJumpHeld = false;
    /// @brief ジャンプ入力がこのフレームで押されたか。
    bool isJumpPressed = false;
    /// @brief ダッシュ入力が押されているか（○／L3／Shift／X）。
    bool isDashHeld = false;
    /// @brief ダッシュ入力がこのフレームで押されたか。
    bool isDashPressed = false;
    /// @brief ロックオン切替入力がこのフレームで押されたか。
    bool isLockOnPressed = false;
    /// @brief 決定入力（Enter／Space／Aボタン）がこのフレームで押されたか。
    bool isConfirmPressed = false;
    /// @brief メニューの上移動がこのフレームで押されたか。
    bool isMenuUpPressed = false;
    /// @brief メニューの下移動がこのフレームで押されたか。
    bool isMenuDownPressed = false;
    bool isMenuLeftPressed = false;
    bool isMenuRightPressed = false;
    /// @brief タブ切替（L1／Q）がこのフレームで押されたか。
    bool isTabLeftPressed = false;
    /// @brief タブ切替（R1／E）がこのフレームで押されたか。
    bool isTabRightPressed = false;
    /// @brief マウスホイールの回転量。奥が正、手前（下スクロール）が負。
    int mouseWheelDelta = 0;
    bool isMouseRightPressed = false;
    /// @brief 戻る入力（X／Bボタン）がこのフレームで押されたか。
    bool isCancelPressed = false;
    /// @brief マウス左クリックがこのフレームで押されたか。
    bool isMouseLeftPressed = false;
    /// @brief マウスカーソルの画面座標。
    int mouseX = 0;
    int mouseY = 0;
    /// @brief ミュート切替入力（M）がこのフレームで押されたか。
    bool isMutePressed = false;
    /// @brief ポーズ相当入力（Options／Start）がこのフレームで押されたか。
    bool isPausePressed = false;
    /// @brief 左トリガーの押し込み量。0.0〜1.0。
    float leftTrigger = 0.0f;
    /// @brief 右トリガーの押し込み量。0.0〜1.0。
    float rightTrigger = 0.0f;
    /// @brief 最後に使われた入力デバイス。
    LastInputDevice lastInputDevice = LastInputDevice::Mouse;
    /// @brief メニュー画面でマウス入力を受け付けるか。
    /// @details カーソルが隠れている間（コントローラー操作中）は
    ///          SceneManager が false にし、ホバーやクリックを無効化する。
    ///          戦闘中は常に true（マウス視点・射撃が有効）。
    bool isMouseInputEnabled = true;
    /// @brief マウス視点（中央固定）を使うか。オプション表示中は false。
    bool isMouseLookEnabled = true;
    /// @brief 現在使っているゲームパッドの種類。
    PadKind padKind = PadKind::None;
    /// @brief ゲームパッドが接続されているか。
    bool isPadConnected = false;
};

/// @brief 入力デバイスをポーリングし、前フレーム状態からエッジを判定する。
/// @details 前フレーム状態を所有することで、隠れた静的状態を持たず、
///          シーン遷移時に Reset でエッジを持ち越さないようにできる。
/// @brief キーコンフィグの割り当て。ゲーム中オプションで変更する。
struct InputBindings {
    std::string keyJump = "Space";
    std::string keyDash = "Shift";
    std::string keyCoinThrow = "F";
    std::string keyReload = "R";
    std::string keyCoinReload = "G";
    std::string keyLockOn = "Q";
    int padJump = 1;
    int padDash = 2;
    int padCoinThrow = 4;
    int padReload = 0;
    int padCoinReload = 5;
    int padLockOn = 3;
};

class InputPoller {
public:
    void SetBindings(const InputBindings& bindings) { bindings_ = bindings; }
    /// @brief 戦闘中のマウス中央固定が有効かを知らせる。
    /// @details 固定中は中央からのずれでマウス移動を検知し、固定の
    ///          切り替え直後の1フレームはプログラムによる移動と
    ///          区別できないため移動検知を止める。
    void SetMouseCaptureActive(bool isActive);
    /// @brief 現在の入力を1回だけ読み取る。
    /// @return このフレームの入力状態。
    /// @param shootTriggerThreshold 射撃トリガー（R2／RT）の発射しきい値。
    ///        0.5〜1.0。ほぼ全押し（既定0.9）で発射する。
    InputState Poll(float shootTriggerThreshold = 0.9f);

    /// @brief 前フレーム状態を破棄する。シーン遷移直後の誤判定を防ぐ。
    void Reset();

    /// @brief 現在のパッドを短く振動させる。非対応パッドでは何も起きない。
    /// @param power 振動の強さ。0〜1000。
    /// @param milliseconds 振動させる時間。
    void Vibrate(int power, int milliseconds);

private:
    // エッジ判定のためだけに前フレームの保持状態を覚える。
    bool wasShootHeld_ = false;
    bool wasCoinThrowHeld_ = false;
    bool wasReloadHeld_ = false;
    bool wasCoinReloadHeld_ = false;
    bool wasJumpHeld_ = false;
    bool wasDashHeld_ = false;
    bool wasLockOnHeld_ = false;
    bool wasConfirmHeld_ = false;
    bool wasMenuUpHeld_ = false;
    bool wasMenuDownHeld_ = false;
    bool wasMenuLeftHeld_ = false;
    bool wasMenuRightHeld_ = false;
    bool wasTabLeftHeld_ = false;
    bool wasTabRightHeld_ = false;
    bool wasMouseRightHeld_ = false;
    InputBindings bindings_;
    bool wasCancelHeld_ = false;
    bool wasMouseLeftHeld_ = false;
    bool wasMuteHeld_ = false;
    bool wasPauseHeld_ = false;
    bool hasPreviousState_ = false;
    LastInputDevice lastInputDevice_ = LastInputDevice::Mouse;
    bool isMouseCaptureActive_ = false;
    bool hasPreviousMousePosition_ = false;
    int previousMouseX_ = 0;
    int previousMouseY_ = 0;
    float mouseMovementAccumulator_ = 0.0f;
    int suppressMouseMovementFrames_ = 0;
    bool wasMouseMiddleHeldForDevice_ = false;
    int activePadId_ = -1; ///< 振動先として使うパッド識別子。
    // DirectInput側がPlayStation配置だと確認できたパッド。
    // XboxはXInputとDirectInputの両方で見えるため、トリガー軸の
    // 静止位置（DualSenseは-1000付近）で見分けてから使う。
    bool isPlayStationPad_[4] = {};

};
