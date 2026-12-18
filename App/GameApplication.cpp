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

/// @brief 矩形同士が同じ位置・大きさか。
bool IsSameRect(const RECT& a, const RECT& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right &&
           a.bottom == b.bottom;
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

    // 適用したつもりでも、拡大率やDPIの変化でウィンドウだけが
    // モニターより大きくなることがある。モニター矩形だけでなく
    // 実際のウィンドウ矩形と描画サイズを確認し、ずれていたら
    // 合わせ直す。
    RECT windowRect{};
    const bool hasWindowRect =
        GetWindowRect(windowHandle, &windowRect) != FALSE;
    int screenWidth = 0;
    int screenHeight = 0;
    int colorBitDepth = 0;
    GetScreenState(&screenWidth, &screenHeight, &colorBitDepth);
    const bool isScreenSizeWrong =
        screenWidth != width || screenHeight != height;
    const bool isWindowRectWrong =
        !hasWindowRect || !IsSameRect(windowRect, monitorRect);
    if (!isScreenSizeWrong && !isWindowRectWrong) {
        return;
    }

    // Windows+Shift+矢印などで別のモニターへ移った、モニターの
    // 解像度が変わった、または拡大率でウィンドウがはみ出した。
    // 移動先モニター全体を覆うよう表示を合わせ直す。
    // UI・レティクル・カメラは描画先サイズから毎回求めるため、
    // 解像度とアスペクト比の変更にそのまま追従する。
    if (isScreenSizeWrong) {
        SetGraphMode(width, height, 32);
        // 表示モードの変更で垂直同期待ちが戻っても、フレームレートが
        // 移動先モニターのリフレッシュレートに引かれないようにする。
        SetWaitVSyncFlag(FALSE);
        SetDrawScreen(DX_SCREEN_BACK);
    }
    // ウィンドウ拡大率は等倍に固定し、ウィンドウ矩形をモニターの
    // 実ピクセル矩形ちょうどへ強制する。描画サイズが合っていても
    // ウィンドウだけ大きい状態をここで直す。
    SetWindowSizeExtendRate(1.0);
    SetWindowPos(windowHandle, HWND_TOP, monitorRect.left, monitorRect.top,
                 width, height, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
}

void GameApplication::Run(bool isTuningPreview, bool isAnimationPreview,
                          bool isFullscreen)
{
    isFullscreen_ = isFullscreen;
    if (isFullscreen_) {
        // 起動直後からモニター全体に収める。リソースを読み込む前に
        // 合わせるため、描画サイズの変更が必要でも影響しない。
        // 次の確認がすぐ来るよう、カウンタを進めておく。
        monitorCheckCounter_ = 14;
        FollowFullscreenMonitor();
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
