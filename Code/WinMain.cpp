/// @file WinMain.cpp
/// @brief Windows向けエントリーポイントとDxLib初期化。

#include <Windows.h>

#include <cstring>

#include "../App/GameApplication.h"
#include "../App/ModelPreviewRenderer.h"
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
bool InitializeDxLib(bool isModelPreview = false)
{
    if (isModelPreview) {
        // プレビュー画像生成は小さなウィンドウで短時間だけ起動する。
        SetGraphMode(512, 512, 32);
        ChangeWindowMode(TRUE);
    } else {
        ConfigureFullscreenDisplay();
    }
    // EffekseerとピクセルシェーダーのためDirect3D 11を使う。
    SetUseDirect3DVersion(DX_DIRECT3D_11);
    if (DxLib_Init() == -1) {
        return false;
    }
    SetBackgroundColor(5, 8, 18);
    SetDrawScreen(DX_SCREEN_BACK);
    return true;
}

} // namespace

/// @brief アプリケーションのエントリーポイント。
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR commandLine, int)
{
    ModelPreviewRequest previewRequest;
    const bool isModelPreview =
        ParseModelPreviewRequest(commandLine, previewRequest);
    if (!InitializeDxLib(isModelPreview)) {
        return -1;
    }
    if (isModelPreview) {
        const int result = RenderModelPreview(previewRequest);
        DxLib_End();
        return result;
    }
    {
        // 外部ツールからのプレビュー起動だけ、開発用モードへ入る。
        const bool isTuningPreview =
            commandLine != nullptr &&
            std::strstr(commandLine, "--tuning-preview") != nullptr;
        // DxLibの終了処理より前に、モデル等のリソースを解放させる。
        GameApplication application;
        application.Run(isTuningPreview);
    }
    DxLib_End();
    return 0;
}
