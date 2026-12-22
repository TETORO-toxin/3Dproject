/// @file GameApplication.cpp
/// @brief メインループの実装。

#include "GameApplication.h"

#include <Windows.h>

#include <algorithm>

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
    if (windowHandle == nullptr || IsIconic(windowHandle) != FALSE ||
        IsWindowVisible(windowHandle) == FALSE) {
        // 最小化中は矩形が特殊な値になるため、復帰してから合わせる。
        pendingMonitorObservations_ = 0;
        return;
    }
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
        pendingMonitorObservations_ = 0;
        appliedMonitorAttempts_ = 0;
        return;
    }

    // Windows+Shift+矢印の移動直後は、Windows側のDPI調整と
    // こちらの合わせ直しが競合しやすい。同じ移動先矩形を2回
    // 連続で観測してから一度だけ適用し、途中の矩形で画面モードを
    // 何度も変えて描画リソースを作り直す事態を避ける。
    if (pendingMonitorLeft_ == monitorRect.left &&
        pendingMonitorTop_ == monitorRect.top &&
        pendingMonitorRight_ == monitorRect.right &&
        pendingMonitorBottom_ == monitorRect.bottom) {
        ++pendingMonitorObservations_;
    } else {
        pendingMonitorLeft_ = monitorRect.left;
        pendingMonitorTop_ = monitorRect.top;
        pendingMonitorRight_ = monitorRect.right;
        pendingMonitorBottom_ = monitorRect.bottom;
        pendingMonitorObservations_ = 1;
    }
    if (pendingMonitorObservations_ < 2) {
        return;
    }

    // 合わせても矩形が一致しない機体（表示倍率の仮想化など）で
    // 0.25秒ごとに画面モード変更を繰り返すと、UIが消えたままに
    // 見える。同じ移動先への試行は3回で打ち切り、描画サイズが
    // 合っている状態を維持する。別のモニターへ移れば再開する。
    const bool isSameAppliedRect =
        appliedMonitorLeft_ == monitorRect.left &&
        appliedMonitorTop_ == monitorRect.top &&
        appliedMonitorRight_ == monitorRect.right &&
        appliedMonitorBottom_ == monitorRect.bottom;
    if (!isSameAppliedRect) {
        appliedMonitorLeft_ = monitorRect.left;
        appliedMonitorTop_ = monitorRect.top;
        appliedMonitorRight_ = monitorRect.right;
        appliedMonitorBottom_ = monitorRect.bottom;
        appliedMonitorAttempts_ = 0;
    }
    if (appliedMonitorAttempts_ >= 3) {
        return;
    }
    ++appliedMonitorAttempts_;
    pendingMonitorObservations_ = 0;

    // 移動先モニター全体を覆うよう表示を合わせ直す。
    // UI・レティクル・カメラは描画先サイズから毎回求めるため、
    // 解像度とアスペクト比の変更にそのまま追従する。
    if (isScreenSizeWrong) {
        SetGraphMode(width, height, 32);
        // 表示モードの変更で垂直同期待ちが戻っても、フレームレートが
        // 移動先モニターのリフレッシュレートに引かれないようにする。
        SetWaitVSyncFlag(FALSE);
        SetDrawScreen(DX_SCREEN_BACK);
        SetDrawArea(0, 0, width, height);
        SetUseZBuffer3D(TRUE);
        SetWriteZBuffer3D(TRUE);
        // メモリから作った画像・フォント・レンダーターゲットは
        // 画面モード変更で復元されないことがあるため、UI側の
        // ハンドルを作り直させる（タイトルUI消失の再発防止）。
        bootLogo_.ReloadGraph();
        sceneManager_.OnScreenModeChanged();
    }
    // ウィンドウ拡大率は等倍に固定し、ウィンドウ矩形をモニターの
    // 実ピクセル矩形ちょうどへ強制する。描画サイズが合っていても
    // ウィンドウだけ大きい状態をここで直す。
    SetWindowSizeExtendRate(1.0);
    SetWindowPos(windowHandle, HWND_TOP, monitorRect.left, monitorRect.top,
                 width, height, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
}

bool GameApplication::RunBootLogo()
{
    const float durationSeconds = std::clamp(
        sceneManager_.GetTuningConfig().GetValues().title.bootLogoSeconds,
        0.5f, 6.0f);
    bootLogo_.Initialize(sceneManager_.GetTuningConfig(),
                         sceneManager_.GetAudioManager());
    sceneManager_.SetBootLogoPlayed(true);
    SetMouseDispFlag(FALSE);

    unsigned int previousMilliseconds = GetNowCount();
    bool isSkipRequested = false;
    while (ProcessMessage() == 0) {
        frameLimiter_.BeginFrame();
        FollowFullscreenMonitor();

        const unsigned int nowMilliseconds = GetNowCount();
        const float deltaTime = std::clamp(
            static_cast<float>(nowMilliseconds - previousMilliseconds) /
                1000.0f,
            0.0f, 0.05f);
        previousMilliseconds = nowMilliseconds;

        // 入力でスキップできる。起動直後の押下を拾わないよう、
        // 最初の0.3秒は受け付けない。
        if (!isSkipRequested && bootLogo_.ElapsedSeconds() > 0.3f &&
            (CheckHitKey(KEY_INPUT_RETURN) != 0 ||
             CheckHitKey(KEY_INPUT_SPACE) != 0 ||
             CheckHitKey(KEY_INPUT_ESCAPE) != 0 ||
             (GetMouseInput() & MOUSE_INPUT_LEFT) != 0 ||
             GetJoypadInputState(DX_INPUT_PAD1) != 0)) {
            isSkipRequested = true;
        }

        bootLogo_.Update(deltaTime);
        ClearDrawScreen();
        bootLogo_.Draw(sceneManager_.InitializeProgress(),
                       !sceneManager_.IsInitializeComplete());
        ScreenFlip();

        if (isSkipRequested) {
            // スキップ時は残りの初期化をそのまま終えてタイトルへ進む。
            while (!sceneManager_.StepInitialize()) {
            }
            bootLogo_.Release();
            return true;
        }
        // 初期化を1段階進める。アニメーションが終わっても初期化が
        // 残っている間は、ロゴを表示したまま待つ。
        const bool isComplete = sceneManager_.StepInitialize();
        if (isComplete && bootLogo_.ElapsedSeconds() >= durationSeconds) {
            bootLogo_.Release();
            return true;
        }
        frameLimiter_.WaitForNextFrame();
    }
    return false;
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
    sceneManager_.BeginInitialize(isTuningPreview, isAnimationPreview);
    const bool isBootLogoEnabled =
        !isTuningPreview && !isAnimationPreview &&
        sceneManager_.GetTuningConfig().GetValues().title.bootLogoEnabled;
    if (isBootLogoEnabled) {
        // 起動直後に窓を出し、ロゴアニメーションの裏で初期化を進める。
        if (!RunBootLogo()) {
            sceneManager_.Shutdown();
            return;
        }
    } else {
        while (!sceneManager_.StepInitialize()) {
        }
    }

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
