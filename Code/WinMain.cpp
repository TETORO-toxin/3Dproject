/// @file WinMain.cpp
/// @brief Windows向けエントリーポイントとDxLib初期化。

#include <Windows.h>

#include "../App/GameApplication.h"
#include "DxLib.h"

namespace {

/// @brief カーソルがあるモニターの解像度でフルスクリーン表示にする。
void ConfigureFullscreenDisplay()
{
    int width = GetSystemMetrics(SM_CXSCREEN);
    int height = GetSystemMetrics(SM_CYSCREEN);

    POINT cursorPosition{};
    if (GetCursorPos(&cursorPosition) != FALSE) {
        const HMONITOR monitor =
            MonitorFromPoint(cursorPosition, MONITOR_DEFAULTTONEAREST);
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        if (GetMonitorInfo(monitor, &monitorInfo) != FALSE) {
            width = monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left;
            height = monitorInfo.rcMonitor.bottom - monitorInfo.rcMonitor.top;
        }
    }

    SetGraphMode(width, height, 32);
    ChangeWindowMode(FALSE);
}

/// @brief DxLibを初期化する。
/// @return 成功した場合はtrue。
bool InitializeDxLib()
{
    ConfigureFullscreenDisplay();
    if (DxLib_Init() == -1) {
        return false;
    }
    SetBackgroundColor(5, 8, 18);
    SetDrawScreen(DX_SCREEN_BACK);
    return true;
}

} // namespace

/// @brief アプリケーションのエントリーポイント。
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    if (!InitializeDxLib()) {
        return -1;
    }
    {
        // DxLibの終了処理より前に、モデル等のリソースを解放させる。
        GameApplication application;
        application.Run();
    }
    DxLib_End();
    return 0;
}
