/// @file Input.cpp
/// @brief 物理入力を読み取り、ゲーム側の操作へ変換する。
/// @details XboxコントローラーはXInput、DualSense等の
///          PlayStation系コントローラーはDirectInputで読み取り、
///          どちらも同じ操作へ対応付ける。両方つながっている場合は
///          実際に入力されている方を優先する。

#include "Input.h"

#include <algorithm>
#include <cmath>

#include "DxLib.h"

namespace {

/// @brief XInput標準のスティックデッドゾーン。
constexpr int kStickDeadZone = 7849;
/// @brief DirectInput軸（-1000〜1000）のデッドゾーン。
constexpr int kDirectAxisDeadZone = 240;
/// @brief 構え（L2／LT）を押したとみなす押し込み量。
constexpr float kAimTriggerThreshold = 0.12f;
/// @brief 射撃（R2／RT）の既定の押し込み量。ほぼ全押しで発射する。
constexpr float kDefaultShootTriggerThreshold = 0.9f;

/// @brief XInputスティックの生値をデッドゾーン補正付きで-1.0〜1.0へ変換する。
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

/// @brief DirectInput軸の生値をデッドゾーン補正付きで-1.0〜1.0へ変換する。
float NormalizeDirectAxis(int rawValue)
{
    const int magnitude = std::abs(rawValue);
    if (magnitude <= kDirectAxisDeadZone) {
        return 0.0f;
    }
    const float normalized =
        static_cast<float>(magnitude - kDirectAxisDeadZone) /
        static_cast<float>(1000 - kDirectAxisDeadZone);
    const float clamped = std::clamp(normalized, 0.0f, 1.0f);
    return rawValue < 0 ? -clamped : clamped;
}

/// @brief DirectInputのトリガー軸（-1000=離す、1000=全押し）を0.0〜1.0へ変換する。
float NormalizeDirectTrigger(int rawValue)
{
    return std::clamp((static_cast<float>(rawValue) + 1000.0f) / 2000.0f,
                      0.0f, 1.0f);
}

/// @brief 押下エッジを判定する。前フレームが無い場合は押下扱いにしない。
bool WasPressed(bool isHeld, bool wasHeld, bool hasPreviousState)
{
    return hasPreviousState && isHeld && !wasHeld;
}

/// @brief パッド1台分の入力を操作単位へ変換したもの。
struct PadSnapshot {
    bool isConnected = false;
    bool isActive = false; ///< ボタン・スティック・トリガーのいずれかが入っているか。
    int padId = -1;
    PadKind kind = PadKind::None;
    float moveX = 0.0f;
    float moveY = 0.0f; ///< 前進が負。
    float cameraX = 0.0f;
    float cameraY = 0.0f; ///< 上が正。
    float leftTrigger = 0.0f;
    float rightTrigger = 0.0f;
    bool jump = false;
    bool dash = false;
    bool lockOn = false;
    bool confirm = false;
    bool cancel = false;
    bool coinThrow = false;
    bool reload = false;
    bool coinReload = false;
    bool aim = false;
    bool shoot = false;
    bool mute = false;
    bool pause = false;
    bool menuUp = false;
    bool menuDown = false;
    bool menuLeft = false;
    bool menuRight = false;
    bool tabLeft = false;
    bool tabRight = false;
    /// @brief デバイス切替の判定に使う、はっきりした操作があったか。
    /// @details スティックのドリフトやトリガーの浅い触れでは立てない。
    bool isDeviceActive = false;
    bool buttons[16] = {}; ///< PSボタン番号で引くための生状態。
};

/// @brief 入力の有無から、使うパッドを選ぶための優先度を返す。
/// @details XboxはXInputとDirectInputの両方で見えることがあるため、
///          入力中ならXInput側を優先し、DualSenseだけ入力中ならそちらを使う。
int PadPriority(const PadSnapshot& pad)
{
    if (!pad.isConnected) {
        return 0;
    }
    if (pad.isActive) {
        return pad.kind == PadKind::Xbox ? 4 : 3;
    }
    return pad.kind == PadKind::Xbox ? 2 : 1;
}

void FinishSnapshot(PadSnapshot& pad, float shootTriggerThreshold,
                    bool triggerCountsAsActivity = true)
{
    pad.aim = pad.leftTrigger > kAimTriggerThreshold;
    // 射撃は浅い引きでは発射せず、ほぼ全押しで初めて発射する。
    pad.shoot = pad.rightTrigger >= shootTriggerThreshold;
    pad.isActive = pad.jump || pad.dash || pad.lockOn || pad.confirm ||
                   pad.cancel || pad.coinThrow || pad.reload ||
                   pad.coinReload || pad.mute ||
                   (triggerCountsAsActivity && (pad.aim || pad.shoot)) ||
                   pad.leftTrigger > 0.8f || pad.rightTrigger > 0.8f ||
                   pad.pause || pad.menuUp || pad.menuDown ||
                   std::abs(pad.moveX) > 0.001f ||
                   std::abs(pad.moveY) > 0.001f ||
                   std::abs(pad.cameraX) > 0.001f ||
                   std::abs(pad.cameraY) > 0.001f;
    bool anyButton = false;
    for (bool buttonState : pad.buttons) {
        anyButton = anyButton || buttonState;
    }
    pad.isDeviceActive =
        anyButton || pad.menuUp || pad.menuDown || pad.menuLeft ||
        pad.menuRight || pad.leftTrigger > 0.25f ||
        pad.rightTrigger > 0.25f ||
        std::hypot(pad.moveX, pad.moveY) > 0.30f ||
        std::hypot(pad.cameraX, pad.cameraY) > 0.30f;
}

/// @brief XInputパッド（Xbox等）を読み取る。
PadSnapshot ReadXboxPad(int padId, float shootTriggerThreshold)
{
    PadSnapshot pad;
    XINPUT_STATE xinputState{};
    if (GetJoypadXInputState(padId, &xinputState) != 0) {
        return pad;
    }
    pad.isConnected = true;
    pad.padId = padId;
    pad.kind = PadKind::Xbox;
    pad.moveX = NormalizeStickAxis(xinputState.ThumbLX);
    pad.moveY = -NormalizeStickAxis(xinputState.ThumbLY);
    pad.cameraX = NormalizeStickAxis(xinputState.ThumbRX);
    pad.cameraY = NormalizeStickAxis(xinputState.ThumbRY);
    pad.leftTrigger =
        std::clamp(static_cast<float>(xinputState.LeftTrigger) / 255.0f,
                   0.0f, 1.0f);
    pad.rightTrigger =
        std::clamp(static_cast<float>(xinputState.RightTrigger) / 255.0f,
                   0.0f, 1.0f);
    // XInputのボタン番号: 0〜3十字、4 Start、5 Back、6/7スティック押し込み、
    // 8 LB、9 RB、12 A、13 B、14 X、15 Y。
    const auto button = [&xinputState](int index) {
        return xinputState.Buttons[index] != 0;
    };
    for (int i = 0; i < 16; ++i) {
        pad.buttons[i] = button(i);
    }
    pad.jump = button(12);
    pad.confirm = button(12); // Startはポーズ専用。決定に含めると開いた直後に閉じる。
    pad.dash = button(13) || button(6);
    pad.cancel = button(13);
    pad.reload = button(14);
    pad.lockOn = button(15) || button(7);
    pad.coinThrow = button(8);
    pad.coinReload = button(9);
    pad.mute = button(5);
    pad.pause = button(4);
    pad.menuUp = button(0);
    pad.menuDown = button(1);
    pad.menuLeft = button(2);
    pad.menuRight = button(3);
    pad.tabLeft = button(8);  // LB
    pad.tabRight = button(9); // RB
    FinishSnapshot(pad, shootTriggerThreshold);
    return pad;
}

/// @brief DirectInputパッド（DualSense等）をPlayStation配置で読み取る。
/// @details DualSenseのボタン番号は 0 □、1 ×、2 ○、3 △、4 L1、5 R1、
///          6 L2、7 R2、8 Create、9 Options、10 L3、11 R3、12 PS、
///          13 タッチパッド。軸は X/Y=左スティック、Z/Rz=右スティック、
///          Rx=L2、Ry=R2。USBでもBluetoothでも同じ並びになる。
PadSnapshot ReadPlayStationPad(int padId, bool& isKnownPlayStation,
                               float shootTriggerThreshold)
{
    PadSnapshot pad;
    DINPUT_JOYSTATE directState{};
    if (GetJoypadDirectInputState(padId, &directState) != 0) {
        return pad;
    }
    if (!isKnownPlayStation) {
        // DualSenseのトリガー軸は離すと-1000付近へ戻る。Xboxの
        // DirectInput表示では同じ軸が右スティックで中央が静止位置のため、
        // 静止位置かPS／タッチパッドボタンで確認できるまで使わない。
        isKnownPlayStation = directState.Rx < -700 ||
                             directState.Ry < -700 ||
                             directState.Buttons[12] != 0 ||
                             directState.Buttons[13] != 0;
        if (!isKnownPlayStation) {
            return pad;
        }
    }
    pad.isConnected = true;
    pad.padId = padId;
    pad.kind = PadKind::PlayStation;
    pad.moveX = NormalizeDirectAxis(directState.X);
    pad.moveY = NormalizeDirectAxis(directState.Y);
    pad.cameraX = NormalizeDirectAxis(directState.Z);
    pad.cameraY = -NormalizeDirectAxis(directState.Rz);
    pad.leftTrigger = NormalizeDirectTrigger(directState.Rx);
    pad.rightTrigger = NormalizeDirectTrigger(directState.Ry);
    const auto button = [&directState](int index) {
        return directState.Buttons[index] != 0;
    };
    // L2はボタンでも構えとして拾う。R2はボタンが浅い引きでも
    // 入ってしまうため使わず、アナログ軸の押し込み量だけで判定する。
    if (button(6)) {
        pad.leftTrigger = std::max(pad.leftTrigger, 1.0f);
    }
    for (int i = 0; i < 14; ++i) {
        pad.buttons[i] = button(i);
    }
    pad.reload = button(0);                    // □
    pad.jump = button(1);                      // ×
    pad.confirm = button(1) || button(13); // Optionsはポーズ専用。決定に含めると開いた直後に閉じる。
    pad.dash = button(2) || button(10);       // ○／L3
    pad.cancel = button(2);                    // ○
    pad.lockOn = button(3) || button(11);      // △／R3
    pad.coinThrow = button(4);                 // L1
    pad.coinReload = button(5);                // R1
    pad.mute = button(8);                      // Create
    pad.pause = button(9);                     // Options
    // 十字キーはハットスイッチ（0=上、9000=右、18000=下、27000=左）。
    const unsigned int pov = directState.POV[0];
    if (pov != 0xffffffffu) {
        pad.menuUp = pov == 0u || pov == 4500u || pov == 31500u;
        pad.menuDown = pov == 13500u || pov == 18000u || pov == 22500u;
        pad.menuLeft = pov == 22500u || pov == 27000u || pov == 31500u;
        pad.menuRight = pov == 4500u || pov == 9000u || pov == 13500u;
    }
    pad.tabLeft = button(4);  // L1
    pad.tabRight = button(5); // R1
    FinishSnapshot(pad, shootTriggerThreshold, false);
    return pad;
}

/// @brief 接続中のパッドから使う1台を選ぶ。無ければ未接続を返す。
PadSnapshot ReadPad(bool (&isPlayStationPad)[4], float shootTriggerThreshold)
{
    const int padIds[] = {DX_INPUT_PAD1, DX_INPUT_PAD2, DX_INPUT_PAD3,
                          DX_INPUT_PAD4};
    PadSnapshot best;
    for (int index = 0; index < 4; ++index) {
        const int padId = padIds[index];
        const PadSnapshot xbox = ReadXboxPad(padId, shootTriggerThreshold);
        if (PadPriority(xbox) > PadPriority(best)) {
            best = xbox;
        }
        const PadSnapshot playStation =
            ReadPlayStationPad(padId, isPlayStationPad[index],
                               shootTriggerThreshold);
        if (PadPriority(playStation) > PadPriority(best)) {
            best = playStation;
        }
    }
    return best;
}

} // namespace

namespace {
/// @brief キー名をDxLibのキーコードへ変換する。不明なら-1。
int KeyCodeForName(const std::string& name)
{
    if (name == "Space") return KEY_INPUT_SPACE;
    if (name == "Shift") return KEY_INPUT_LSHIFT;
    if (name == "Enter") return KEY_INPUT_RETURN;
    if (name == "Tab") return KEY_INPUT_TAB;
    if (name.size() == 1) {
        const char c = name[0];
        if (c >= 'A' && c <= 'Z') {
            static const int kCodes[] = {
                KEY_INPUT_A, KEY_INPUT_B, KEY_INPUT_C, KEY_INPUT_D,
                KEY_INPUT_E, KEY_INPUT_F, KEY_INPUT_G, KEY_INPUT_H,
                KEY_INPUT_I, KEY_INPUT_J, KEY_INPUT_K, KEY_INPUT_L,
                KEY_INPUT_M, KEY_INPUT_N, KEY_INPUT_O, KEY_INPUT_P,
                KEY_INPUT_Q, KEY_INPUT_R, KEY_INPUT_S, KEY_INPUT_T,
                KEY_INPUT_U, KEY_INPUT_V, KEY_INPUT_W, KEY_INPUT_X,
                KEY_INPUT_Y, KEY_INPUT_Z};
            return kCodes[c - 'A'];
        }
        if (c >= '0' && c <= '9') {
            static const int kCodes[] = {
                KEY_INPUT_0, KEY_INPUT_1, KEY_INPUT_2, KEY_INPUT_3,
                KEY_INPUT_4, KEY_INPUT_5, KEY_INPUT_6, KEY_INPUT_7,
                KEY_INPUT_8, KEY_INPUT_9};
            return kCodes[c - '0'];
        }
    }
    return -1;
}
bool IsBoundKeyHeld(const std::string& name)
{
    if (name == "Shift") {
        return CheckHitKey(KEY_INPUT_LSHIFT) != 0 ||
               CheckHitKey(KEY_INPUT_RSHIFT) != 0;
    }
    const int code = KeyCodeForName(name);
    return code >= 0 && CheckHitKey(code) != 0;
}
} // namespace

InputState InputPoller::Poll(float shootTriggerThreshold)
{
    shootTriggerThreshold =
        std::clamp(shootTriggerThreshold, 0.5f, 1.0f);
    InputState state;

    // パッドとキーボード・マウスは排他にせず、両方の入力を受け付ける。
    // 接続したまま放置されたパッドでキーボード操作が効かなくなるのを防ぐ。
    PadSnapshot pad = ReadPad(isPlayStationPad_, shootTriggerThreshold);
    if (pad.kind == PadKind::PlayStation) {
        const auto bound = [&pad](int index) {
            return index >= 0 && index < 16 && pad.buttons[index];
        };
        pad.jump = bound(bindings_.padJump);
        pad.dash = bound(bindings_.padDash) || pad.buttons[10];
        pad.coinThrow = bound(bindings_.padCoinThrow);
        pad.reload = bound(bindings_.padReload);
        pad.coinReload = bound(bindings_.padCoinReload);
        pad.lockOn = bound(bindings_.padLockOn) || pad.buttons[11];
        pad.confirm = pad.jump || pad.buttons[13]; // Optionsはポーズ専用。
        pad.cancel = pad.buttons[2];
    }
    activePadId_ = pad.isConnected ? pad.padId : -1;
    state.padKind = pad.kind;
    state.isPadConnected = pad.isConnected;
    state.leftTrigger = pad.leftTrigger;
    state.rightTrigger = pad.rightTrigger;
    state.cameraStickX = pad.cameraX;
    state.cameraStickY = pad.cameraY;
    state.isCameraStickActive =
        std::abs(state.cameraStickX) > 0.001f ||
        std::abs(state.cameraStickY) > 0.001f;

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
        std::abs(pad.moveX) > 0.001f || std::abs(pad.moveY) > 0.001f;
    state.moveX = isPadStickActive ? pad.moveX : keyboardMoveX;
    state.moveY = isPadStickActive ? pad.moveY : keyboardMoveY;

    const int mouseInput = GetMouseInput();
    const bool isMouseLeftHeld = (mouseInput & MOUSE_INPUT_LEFT) != 0;
    const bool isMouseRightHeld = (mouseInput & MOUSE_INPUT_RIGHT) != 0;
    const bool isMouseMiddleHeld = (mouseInput & MOUSE_INPUT_MIDDLE) != 0;

    const bool isJumpHeld = pad.jump || IsBoundKeyHeld(bindings_.keyJump);
    const bool isDashHeld = pad.dash || IsBoundKeyHeld(bindings_.keyDash);
    const bool isLockOnHeld = pad.lockOn || IsBoundKeyHeld(bindings_.keyLockOn);
    const bool isConfirmHeld = CheckHitKey(KEY_INPUT_RETURN) != 0 ||
                               CheckHitKey(KEY_INPUT_SPACE) != 0 ||
                               pad.confirm;
    const bool isMuteHeld = CheckHitKey(KEY_INPUT_M) != 0 || pad.mute;
    const bool isPauseHeld = pad.pause || CheckHitKey(KEY_INPUT_ESCAPE) != 0;
    // メニュー移動は十字キーと左スティックの倒し込みをエッジとして扱う。
    const bool isMenuUpHeld = CheckHitKey(KEY_INPUT_W) != 0 ||
                              CheckHitKey(KEY_INPUT_UP) != 0 ||
                              pad.menuUp || pad.moveY < -0.55f;
    const bool isMenuDownHeld = CheckHitKey(KEY_INPUT_S) != 0 ||
                                CheckHitKey(KEY_INPUT_DOWN) != 0 ||
                                pad.menuDown || pad.moveY > 0.55f;
    const bool isCancelHeld = CheckHitKey(KEY_INPUT_X) != 0 ||
                              CheckHitKey(KEY_INPUT_BACK) != 0 ||
                              pad.cancel;
    GetMousePoint(&state.mouseX, &state.mouseY);
    // ホイールは前回呼び出しからの回転量。毎フレーム1回だけ読む。
    state.mouseWheelDelta = GetMouseWheelRotVol();

    // 右クリック／LT・L2で構え、左クリック／RT・R2で射撃する。
    // コインはF／中クリック／LB・L1、リロードはR／X・□に分け、
    // 構え・ロックオン・ダッシュ・ジャンプと競合させない。
    state.isAimHeld = isMouseRightHeld || pad.aim;
    state.isShootHeld = isMouseLeftHeld || pad.shoot;
    state.isShootPressed =
        WasPressed(state.isShootHeld, wasShootHeld_, hasPreviousState_);
    const bool isCoinThrowHeld = pad.coinThrow ||
                                 IsBoundKeyHeld(bindings_.keyCoinThrow) ||
                                 isMouseMiddleHeld;
    state.isCoinThrowHeld = isCoinThrowHeld;
    state.isCoinThrowPressed =
        WasPressed(isCoinThrowHeld, wasCoinThrowHeld_, hasPreviousState_);
    const bool isReloadHeld = pad.reload || IsBoundKeyHeld(bindings_.keyReload);
    state.isReloadPressed =
        WasPressed(isReloadHeld, wasReloadHeld_, hasPreviousState_);
    // コイン専用リロードはG／RB・R1。銃のリロード（R／X・□）と分ける。
    const bool isCoinReloadHeld =
        pad.coinReload || IsBoundKeyHeld(bindings_.keyCoinReload);
    state.isCoinReloadPressed =
        WasPressed(isCoinReloadHeld, wasCoinReloadHeld_, hasPreviousState_);
    state.isJumpHeld = isJumpHeld;
    state.isJumpPressed = WasPressed(isJumpHeld, wasJumpHeld_, hasPreviousState_);
    state.isDashHeld = isDashHeld;
    state.isDashPressed = WasPressed(isDashHeld, wasDashHeld_, hasPreviousState_);
    state.isLockOnPressed = WasPressed(isLockOnHeld, wasLockOnHeld_, hasPreviousState_);
    state.isConfirmPressed = WasPressed(isConfirmHeld, wasConfirmHeld_, hasPreviousState_);
    state.isMenuUpPressed = WasPressed(isMenuUpHeld, wasMenuUpHeld_, hasPreviousState_);
    state.isMenuDownPressed =
        WasPressed(isMenuDownHeld, wasMenuDownHeld_, hasPreviousState_);
    state.isCancelPressed = WasPressed(isCancelHeld, wasCancelHeld_, hasPreviousState_);
    state.isMouseLeftPressed =
        WasPressed(isMouseLeftHeld, wasMouseLeftHeld_, hasPreviousState_);
    state.isMutePressed = WasPressed(isMuteHeld, wasMuteHeld_, hasPreviousState_);
    state.isPausePressed =
        WasPressed(isPauseHeld, wasPauseHeld_, hasPreviousState_);

    const bool isMenuLeftHeld = CheckHitKey(KEY_INPUT_A) != 0 ||
                                CheckHitKey(KEY_INPUT_LEFT) != 0 ||
                                pad.menuLeft || pad.moveX < -0.55f;
    const bool isMenuRightHeld = CheckHitKey(KEY_INPUT_D) != 0 ||
                                 CheckHitKey(KEY_INPUT_RIGHT) != 0 ||
                                 pad.menuRight || pad.moveX > 0.55f;
    state.isMenuLeftPressed =
        WasPressed(isMenuLeftHeld, wasMenuLeftHeld_, hasPreviousState_);
    state.isMenuRightPressed =
        WasPressed(isMenuRightHeld, wasMenuRightHeld_, hasPreviousState_);
    state.isMouseRightPressed =
        WasPressed(isMouseRightHeld, wasMouseRightHeld_, hasPreviousState_);
    const bool isTabLeftHeld = pad.tabLeft ||
                               CheckHitKey(KEY_INPUT_Q) != 0;
    const bool isTabRightHeld = pad.tabRight ||
                                CheckHitKey(KEY_INPUT_E) != 0;
    state.isTabLeftPressed =
        WasPressed(isTabLeftHeld, wasTabLeftHeld_, hasPreviousState_);
    state.isTabRightPressed =
        WasPressed(isTabRightHeld, wasTabRightHeld_, hasPreviousState_);
    wasTabLeftHeld_ = isTabLeftHeld;
    wasTabRightHeld_ = isTabRightHeld;
    wasMenuLeftHeld_ = isMenuLeftHeld;
    wasMenuRightHeld_ = isMenuRightHeld;
    wasMouseRightHeld_ = isMouseRightHeld;

    wasShootHeld_ = state.isShootHeld;
    wasCoinThrowHeld_ = isCoinThrowHeld;
    wasReloadHeld_ = isReloadHeld;
    wasCoinReloadHeld_ = isCoinReloadHeld;
    wasJumpHeld_ = isJumpHeld;
    wasDashHeld_ = isDashHeld;
    wasLockOnHeld_ = isLockOnHeld;
    wasConfirmHeld_ = isConfirmHeld;
    wasMenuUpHeld_ = isMenuUpHeld;
    wasMenuDownHeld_ = isMenuDownHeld;
    wasCancelHeld_ = isCancelHeld;
    wasMouseLeftHeld_ = isMouseLeftHeld;
    wasMuteHeld_ = isMuteHeld;
    wasPauseHeld_ = isPauseHeld;
    hasPreviousState_ = true;

    // 最後に使ったデバイスを判定する。コントローラーの操作を最優先にし、
    // 次にマウスのクリック／移動、最後にキーボードを見る。微小な移動や
    // スティックのドリフトで頻繁に切り替わらないよう、移動量は
    // 蓄積してしきい値を超えたときだけマウス操作とみなす。
    float mouseMovement = 0.0f;
    if (suppressMouseMovementFrames_ > 0) {
        --suppressMouseMovementFrames_;
        mouseMovementAccumulator_ = 0.0f;
    } else if (isMouseCaptureActive_) {
        // 中央固定中は中央からのずれがそのまま移動量になる。
        int screenWidth = 1280;
        int screenHeight = 720;
        GetDrawScreenSize(&screenWidth, &screenHeight);
        mouseMovement = std::hypot(
            static_cast<float>(state.mouseX - screenWidth / 2),
            static_cast<float>(state.mouseY - screenHeight / 2));
    } else if (hasPreviousMousePosition_) {
        mouseMovement = std::hypot(
            static_cast<float>(state.mouseX - previousMouseX_),
            static_cast<float>(state.mouseY - previousMouseY_));
    }
    previousMouseX_ = state.mouseX;
    previousMouseY_ = state.mouseY;
    hasPreviousMousePosition_ = true;
    mouseMovementAccumulator_ =
        mouseMovementAccumulator_ * 0.6f + mouseMovement;
    const bool isMouseActive =
        state.isMouseLeftPressed || state.isMouseRightPressed ||
        WasPressed(isMouseMiddleHeld, wasMouseMiddleHeldForDevice_,
                   hasPreviousState_) ||
        mouseMovementAccumulator_ >= 8.0f;
    if (isMouseActive) {
        mouseMovementAccumulator_ = 0.0f;
    }
    wasMouseMiddleHeldForDevice_ = isMouseMiddleHeld;
    const bool isKeyboardActive =
        keyboardMoveX != 0.0f || keyboardMoveY != 0.0f ||
        CheckHitKey(KEY_INPUT_ESCAPE) != 0 ||
        CheckHitKey(KEY_INPUT_RETURN) != 0 ||
        CheckHitKey(KEY_INPUT_SPACE) != 0 ||
        IsBoundKeyHeld(bindings_.keyJump) ||
        IsBoundKeyHeld(bindings_.keyDash) ||
        IsBoundKeyHeld(bindings_.keyCoinThrow) ||
        IsBoundKeyHeld(bindings_.keyReload) ||
        IsBoundKeyHeld(bindings_.keyCoinReload) ||
        IsBoundKeyHeld(bindings_.keyLockOn);
    if (pad.isDeviceActive) {
        lastInputDevice_ = LastInputDevice::Controller;
    } else if (isMouseActive) {
        lastInputDevice_ = LastInputDevice::Mouse;
    } else if (isKeyboardActive) {
        lastInputDevice_ = LastInputDevice::Keyboard;
    }
    state.lastInputDevice = lastInputDevice_;

    return state;
}

void InputPoller::SetMouseCaptureActive(bool isActive)
{
    if (isMouseCaptureActive_ == isActive) {
        return;
    }
    isMouseCaptureActive_ = isActive;
    // 固定の開始・解除直後はカーソル位置がプログラム側で動くため、
    // その移動をマウス操作と誤判定しないよう1フレーム止める。
    suppressMouseMovementFrames_ = 1;
    mouseMovementAccumulator_ = 0.0f;
    hasPreviousMousePosition_ = false;
}

void InputPoller::Reset()
{
    wasShootHeld_ = false;
    wasCoinThrowHeld_ = false;
    wasReloadHeld_ = false;
    wasCoinReloadHeld_ = false;
    wasJumpHeld_ = false;
    wasDashHeld_ = false;
    wasLockOnHeld_ = false;
    wasConfirmHeld_ = false;
    wasMenuUpHeld_ = false;
    wasMenuDownHeld_ = false;
    wasMenuLeftHeld_ = false;
    wasMenuRightHeld_ = false;
    wasTabLeftHeld_ = false;
    wasTabRightHeld_ = false;
    wasMouseRightHeld_ = false;
    wasCancelHeld_ = false;
    wasMouseLeftHeld_ = false;
    wasMuteHeld_ = false;
    wasPauseHeld_ = false;
    hasPreviousState_ = false;
    hasPreviousMousePosition_ = false;
    mouseMovementAccumulator_ = 0.0f;
    // 最後に使ったデバイスはシーン遷移でも引き継ぐ。
}

void InputPoller::Vibrate(int power, int milliseconds)
{
    if (activePadId_ < 0) {
        return;
    }
    // DualSenseはDirectInput経由では振動しないことがあるため、
    // そちらの振動はHID出力レポート側で扱い、ここは失敗しても無視する。
    StartJoypadVibration(activePadId_, std::clamp(power, 0, 1000),
                         std::max(0, milliseconds), -1);
}
