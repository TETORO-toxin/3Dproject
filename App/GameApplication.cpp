/// @file GameApplication.cpp
/// @brief メインループの実装。

#include "GameApplication.h"

#include <Windows.h>

#include "DxLib.h"

namespace {

/// @brief ウィンドウが今あるモニターの矩形を返す。
/// @return 取得できた場合はtrue。
bool GetWindowMonitorRect(HWND windowHandle, RECT& monitorRect)
{
    if (windowHandle == nullptr) {
        return false;
    }
    const HMONITOR monitor =
        MonitorFromWindow(windowHandle, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (GetMonitorInfo(monitor, &monitorInfo) == FALSE) {
        return false;
    }
    monitorRect = monitorInfo.rcMonitor;
    return true;
}

} // namespace

void GameApplication::FollowFullscreenMonitor()
{
    if (!isFullscreen_) {
        return;
    }
    // 毎フレーム調べる必要はない。約0.25秒ごとに確認する。
    if (++monitorCheckCounter_ < 15) {
        return;
    }
    monitorCheckCounter_ = 0;

    const HWND windowHandle = GetMainWindowHandle();
    RECT monitorRect{};
    if (!GetWindowMonitorRect(windowHandle, monitorRect)) {
        return;
    }
    const int width = monitorRect.right - monitorRect.left;
    const int height = monitorRect.bottom - monitorRect.top;
    if (width <= 0 || height <= 0) {
        return;
    }
    if (hasAppliedMonitor_ && monitorRect.left == appliedMonitorLeft_ &&
        monitorRect.top == appliedMonitorTop_ &&
        width == appliedMonitorWidth_ && height == appliedMonitorHeight_) {
        return;
    }

    // Windows+Shift+矢印などで別のモニターへ移った、またはモニターの
    // 解像度が変わった。移動先モニター全体を覆うよう表示を合わせ直す。
    // UI・レティクル・カメラは描画先サイズから毎回求めるため、
    // 解像度とアスペクト比の変更にそのまま追従する。
    SetGraphMode(width, height, 32);
    // 表示モードの変更で垂直同期待ちが戻っても、フレームレートが
    // 移動先モニターのリフレッシュレートに引かれないようにする。
    SetWaitVSyncFlag(FALSE);
    SetWindowPos(windowHandle, HWND_TOP, monitorRect.left, monitorRect.top,
                 width, height, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    SetDrawScreen(DX_SCREEN_BACK);

    // 適用できなくても同じ目標へ繰り返し試行しない。モニターが
    // 変わったときに改めて合わせる。
    hasAppliedMonitor_ = true;
    appliedMonitorLeft_ = monitorRect.left;
    appliedMonitorTop_ = monitorRect.top;
    appliedMonitorWidth_ = width;
    appliedMonitorHeight_ = height;
}

void GameApplication::Run(bool isTuningPreview, bool isAnimationPreview,
                          bool isFullscreen)
{
    isFullscreen_ = isFullscreen;
    if (isFullscreen_) {
        // 起動時のモニターは表示設定済みとして記録し、移動したときだけ
        // 合わせ直す。
        RECT monitorRect{};
        if (GetWindowMonitorRect(GetMainWindowHandle(), monitorRect)) {
            hasAppliedMonitor_ = true;
            appliedMonitorLeft_ = monitorRect.left;
            appliedMonitorTop_ = monitorRect.top;
            appliedMonitorWidth_ = monitorRect.right - monitorRect.left;
            appliedMonitorHeight_ = monitorRect.bottom - monitorRect.top;
        }
    }
    sceneManager_.Initialize(isTuningPreview, isAnimationPreview);

    // ESCでは終了しない。終了はタイトルの「終了」から行う。
    while (ProcessMessage() == 0 && !sceneManager_.IsExitRequested()) {
        frameLimiter_.BeginFrame();
        FollowFullscreenMonitor();
        ClearDrawScreen();
        sceneManager_.Update();
        ScreenFlip();
        frameLimiter_.WaitForNextFrame();
    }
    // DxLib終了より前に、ループ中のBGMと再生中のSEを止める。
    sceneManager_.Shutdown();
}
