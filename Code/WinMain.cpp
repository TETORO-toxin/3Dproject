/// @file WinMain.cpp
/// @brief Windows向けエントリーポイントとDxLib初期化。

#include <Windows.h>

#include <cstdlib>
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

    // ウィンドウ／フルスクリーンの切替は、解像度設定より前に行う。
    ChangeWindowMode(FALSE);
    SetGraphMode(width, height, 32);
}

/// @brief 表示モードの指定。
struct DisplayOptions {
    bool isFullscreen = true; // 引数なしの従来挙動はフルスクリーン。
    int width = 1280;
    int height = 720;
};

/// @brief --fullscreen / --windowed / --resolution=幅x高さ を読む。
DisplayOptions ParseDisplayOptions(const char* commandLine)
{
    DisplayOptions options;
    if (commandLine == nullptr) {
        return options;
    }
    if (std::strstr(commandLine, "--windowed") != nullptr) {
        options.isFullscreen = false;
    }
    if (std::strstr(commandLine, "--fullscreen") != nullptr) {
        options.isFullscreen = true;
    }
    const char* resolution =
        std::strstr(commandLine, "--resolution=");
    if (resolution != nullptr) {
        resolution += std::strlen("--resolution=");
        char* separator = nullptr;
        const long width = std::strtol(resolution, &separator, 10);
        if (separator != nullptr &&
            (*separator == 'x' || *separator == 'X')) {
            char* end = nullptr;
            const long height = std::strtol(separator + 1, &end, 10);
            if (end != separator + 1 && width >= 640 && width <= 7680 &&
                height >= 360 && height <= 4320) {
                options.width = static_cast<int>(width);
                options.height = static_cast<int>(height);
            }
        }
    }
    return options;
}

/// @brief DxLibを初期化する。
/// @return 成功した場合はtrue。
bool InitializeDxLib(bool isModelPreview = false,
                     const DisplayOptions& display = DisplayOptions{})
{
    if (isModelPreview) {
        // 生成用モードは画面外の小さなウィンドウで短時間だけ起動し、
        // 初期化直後に隠してフォーカスを奪わない。
        ChangeWindowMode(TRUE);
        SetGraphMode(512, 512, 32);
        SetWindowStyleMode(2);
        SetWindowInitPosition(-10000, -10000);
        SetAlwaysRunFlag(TRUE);
    } else if (display.isFullscreen) {
        ConfigureFullscreenDisplay();
    } else {
        // ChangeWindowMode を先に呼ぶ。後から呼ぶと解像度設定が
        // 巻き戻り、ウィンドウモードにならないことがある。
        ChangeWindowMode(TRUE);
        SetGraphMode(display.width, display.height, 32);
    }
    // EffekseerとピクセルシェーダーのためDirect3D 11を使う。
    SetUseDirect3DVersion(DX_DIRECT3D_11);
    if (DxLib_Init() == -1) {
        return false;
    }
    if (isModelPreview) {
        const HWND windowHandle = GetMainWindowHandle();
        if (windowHandle != nullptr) {
            ShowWindow(windowHandle, SW_HIDE);
        }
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
    ModelMeshExportRequest meshExportRequest;
    const bool isModelMeshExport =
        ParseModelMeshExportRequest(commandLine, meshExportRequest);
    const DisplayOptions displayOptions = ParseDisplayOptions(commandLine);
    if (!InitializeDxLib(isModelPreview || isModelMeshExport,
                         displayOptions)) {
        if (isModelPreview) {
            WriteGenerationLog(previewRequest.outputPath, -1,
                               "DxLib initialization failed");
        } else if (isModelMeshExport) {
            WriteGenerationLog(meshExportRequest.outputPath, -1,
                               "DxLib initialization failed");
        }
        return -1;
    }
    if (isModelPreview) {
        const int result = RenderModelPreview(previewRequest);
        DxLib_End();
        return result;
    }
    if (isModelMeshExport) {
        const int result = ExportModelMesh(meshExportRequest);
        DxLib_End();
        return result;
    }
    {
        // 外部ツールからのプレビュー起動だけ、開発用モードへ入る。
        const bool isTuningPreview =
            commandLine != nullptr &&
            std::strstr(commandLine, "--tuning-preview") != nullptr;
        const bool isAnimationPreview =
            commandLine != nullptr &&
            std::strstr(commandLine, "--animation-preview") != nullptr;
        // DxLibの終了処理より前に、モデル等のリソースを解放させる。
        GameApplication application;
        application.Run(isTuningPreview, isAnimationPreview);
    }
    DxLib_End();
    return 0;
}
