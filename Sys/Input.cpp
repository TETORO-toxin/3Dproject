/// @file Input.cpp
/// @brief 物理入力を読み取り、ゲーム側の操作へ変換する。

#include "Input.h"

#include <algorithm>
#include <cmath>

#include "DxLib.h"

namespace {

/// @brief XInput標準のスティックデッドゾーン。
constexpr int kStickDeadZone = 7849;

/// @brief スティックの生値をデッドゾーン補正付きで-1.0〜1.0へ変換する。
float NormalizeStickAxis(short rawValue)
{
    const int value = static_cast<int>(rawValue);
    const int magnitude = std::abs(value);
    if (magnitude <= kStickDeadZone) {
        return 0.0f;
    }
    const float normalized = static_cast<float>(magnitude - kStickDeadZone) /
                             static_cast<float>(32767 - kStickDeadZone);
    const float clamped = std::clamp(normalized, 0.0f, 1.0f);
    return value < 0 ? -clamped : clamped;
}

/// @brief 押下エッジを判定する。前フレームが無い場合は押下扱いにしない。
bool WasPressed(bool isHeld, bool wasHeld, bool hasPreviousState)
{
    return hasPreviousState && isHeld && !wasHeld;
}

} // namespace

InputState InputPoller::Poll()
{
    InputState state;

    // パッドとキーボード・マウスは排他にせず、両方の入力を受け付ける。
    // 接続したまま放置されたパッドでキーボード操作が効かなくなるのを防ぐ。
    XINPUT_STATE xinputState{};
    GetJoypadXInputState(DX_INPUT_PAD1, &xinputState);
    const int padButtons = GetJoypadInputState(DX_INPUT_PAD1);

    const float padMoveX = NormalizeStickAxis(xinputState.ThumbLX);
    const float padMoveY = -NormalizeStickAxis(xinputState.ThumbLY);
    state.cameraStickX = NormalizeStickAxis(xinputState.ThumbRX);
    state.cameraStickY = NormalizeStickAxis(xinputState.ThumbRY);
    state.isCameraStickActive =
        std::abs(state.cameraStickX) > 0.001f || std::abs(state.cameraStickY) > 0.001f;

    float keyboardMoveX = 0.0f;
    float keyboardMoveY = 0.0f;
    if (CheckHitKey(KEY_INPUT_D) != 0 || CheckHitKey(KEY_INPUT_RIGHT) != 0) {
        keyboardMoveX += 1.0f;
    }
    if (CheckHitKey(KEY_INPUT_A) != 0 || CheckHitKey(KEY_INPUT_LEFT) != 0) {
        keyboardMoveX -= 1.0f;
    }
    if (CheckHitKey(KEY_INPUT_W) != 0 || CheckHitKey(KEY_INPUT_UP) != 0) {
        keyboardMoveY -= 1.0f;
    }
    if (CheckHitKey(KEY_INPUT_S) != 0 || CheckHitKey(KEY_INPUT_DOWN) != 0) {
        keyboardMoveY += 1.0f;
    }
    const float keyboardMagnitude = std::hypot(keyboardMoveX, keyboardMoveY);
    if (keyboardMagnitude > 1.0f) {
        keyboardMoveX /= keyboardMagnitude;
        keyboardMoveY /= keyboardMagnitude;
    }

    const bool isPadStickActive =
        std::abs(padMoveX) > 0.001f || std::abs(padMoveY) > 0.001f;
    state.moveX = isPadStickActive ? padMoveX : keyboardMoveX;
    state.moveY = isPadStickActive ? padMoveY : keyboardMoveY;

    const int mouseInput = GetMouseInput();
    const bool isMouseLeftHeld = (mouseInput & MOUSE_INPUT_LEFT) != 0;
    const bool isMouseRightHeld = (mouseInput & MOUSE_INPUT_RIGHT) != 0;
    const bool isMouseMiddleHeld = (mouseInput & MOUSE_INPUT_MIDDLE) != 0;

    const bool isJumpHeld = (padButtons & PAD_INPUT_1) != 0 ||
                            CheckHitKey(KEY_INPUT_SPACE) != 0 ||
                            CheckHitKey(KEY_INPUT_Z) != 0;
    const bool isDodgeHeld = (padButtons & PAD_INPUT_2) != 0 ||
                             CheckHitKey(KEY_INPUT_X) != 0;
    const bool isLockOnHeld = (padButtons & PAD_INPUT_4) != 0 ||
                              CheckHitKey(KEY_INPUT_Q) != 0;
    const bool isConfirmHeld = CheckHitKey(KEY_INPUT_RETURN) != 0 ||
                               CheckHitKey(KEY_INPUT_SPACE) != 0 ||
                               (padButtons & PAD_INPUT_1) != 0;
    const bool isMuteHeld = CheckHitKey(KEY_INPUT_M) != 0;
    // メニュー移動は十字キーと左スティックの倒し込みをエッジとして扱う。
    const bool isMenuUpHeld = CheckHitKey(KEY_INPUT_W) != 0 ||
                              CheckHitKey(KEY_INPUT_UP) != 0 ||
                              (padButtons & PAD_INPUT_UP) != 0 ||
                              padMoveY < -0.55f;
    const bool isMenuDownHeld = CheckHitKey(KEY_INPUT_S) != 0 ||
                                CheckHitKey(KEY_INPUT_DOWN) != 0 ||
                                (padButtons & PAD_INPUT_DOWN) != 0 ||
                                padMoveY > 0.55f;
    const bool isCancelHeld = CheckHitKey(KEY_INPUT_X) != 0 ||
                              CheckHitKey(KEY_INPUT_BACK) != 0 ||
                              (padButtons & PAD_INPUT_2) != 0;
    GetMousePoint(&state.mouseX, &state.mouseY);

    // 右クリック／LTで構え、左クリック／RTで射撃する。
    // コインはF／中クリック／LB、リロードはR／Xボタンに分け、
    // 構え・ロックオン・回避・ジャンプと競合させない。
    constexpr int kTriggerThreshold = 30;
    state.isAimHeld = isMouseRightHeld ||
                      xinputState.LeftTrigger > kTriggerThreshold;
    state.isShootHeld = isMouseLeftHeld ||
                        xinputState.RightTrigger > kTriggerThreshold;
    state.isShootPressed =
        WasPressed(state.isShootHeld, wasShootHeld_, hasPreviousState_);
    const bool isCoinThrowHeld = (padButtons & PAD_INPUT_5) != 0 ||
                                 xinputState.Buttons[8] != 0 ||
                                 CheckHitKey(KEY_INPUT_F) != 0 ||
                                 CheckHitKey(KEY_INPUT_C) != 0 ||
                                 isMouseMiddleHeld;
    state.isCoinThrowPressed =
        WasPressed(isCoinThrowHeld, wasCoinThrowHeld_, hasPreviousState_);
    const bool isReloadHeld = (padButtons & PAD_INPUT_3) != 0 ||
                              xinputState.Buttons[12] != 0 ||
                              CheckHitKey(KEY_INPUT_R) != 0;
    state.isReloadPressed =
        WasPressed(isReloadHeld, wasReloadHeld_, hasPreviousState_);
    // コイン専用リロードはG／RB。銃のリロード（R／X）と分ける。
    const bool isCoinReloadHeld = (padButtons & PAD_INPUT_6) != 0 ||
                                  xinputState.Buttons[9] != 0 ||
                                  CheckHitKey(KEY_INPUT_G) != 0;
    state.isCoinReloadPressed =
        WasPressed(isCoinReloadHeld, wasCoinReloadHeld_, hasPreviousState_);
    state.isJumpHeld = isJumpHeld;
    state.isJumpPressed = WasPressed(isJumpHeld, wasJumpHeld_, hasPreviousState_);
    state.isDodgePressed = WasPressed(isDodgeHeld, wasDodgeHeld_, hasPreviousState_);
    state.isLockOnPressed = WasPressed(isLockOnHeld, wasLockOnHeld_, hasPreviousState_);
    state.isConfirmPressed = WasPressed(isConfirmHeld, wasConfirmHeld_, hasPreviousState_);
    state.isMenuUpPressed = WasPressed(isMenuUpHeld, wasMenuUpHeld_, hasPreviousState_);
    state.isMenuDownPressed =
        WasPressed(isMenuDownHeld, wasMenuDownHeld_, hasPreviousState_);
    state.isCancelPressed = WasPressed(isCancelHeld, wasCancelHeld_, hasPreviousState_);
    state.isMouseLeftPressed =
        WasPressed(isMouseLeftHeld, wasMouseLeftHeld_, hasPreviousState_);
    state.isMutePressed = WasPressed(isMuteHeld, wasMuteHeld_, hasPreviousState_);

    wasShootHeld_ = state.isShootHeld;
    wasCoinThrowHeld_ = isCoinThrowHeld;
    wasReloadHeld_ = isReloadHeld;
    wasCoinReloadHeld_ = isCoinReloadHeld;
    wasJumpHeld_ = isJumpHeld;
    wasDodgeHeld_ = isDodgeHeld;
    wasLockOnHeld_ = isLockOnHeld;
    wasConfirmHeld_ = isConfirmHeld;
    wasMenuUpHeld_ = isMenuUpHeld;
    wasMenuDownHeld_ = isMenuDownHeld;
    wasCancelHeld_ = isCancelHeld;
    wasMouseLeftHeld_ = isMouseLeftHeld;
    wasMuteHeld_ = isMuteHeld;
    hasPreviousState_ = true;

    return state;
}

void InputPoller::Reset()
{
    wasShootHeld_ = false;
    wasCoinThrowHeld_ = false;
    wasReloadHeld_ = false;
    wasCoinReloadHeld_ = false;
    wasJumpHeld_ = false;
    wasDodgeHeld_ = false;
    wasLockOnHeld_ = false;
    wasConfirmHeld_ = false;
    wasMenuUpHeld_ = false;
    wasMenuDownHeld_ = false;
    wasCancelHeld_ = false;
    wasMouseLeftHeld_ = false;
    wasMuteHeld_ = false;
    hasPreviousState_ = false;
}
