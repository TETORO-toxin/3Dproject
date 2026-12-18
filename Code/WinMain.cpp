/// @file WinMain.cpp
/// @brief Windows向けエントリーポイントとDxLib初期化。

#include <Windows.h>

#include <cstdlib>
#include <cstring>

#include "../App/GameApplication.h"
#include "../App/ModelPreviewRenderer.h"
#include "DxLib.h"

namespace {

/// @brief モニターごとのDPIで座標と解像度を実ピクセルで扱えるようにする。
/// @details 拡大率の違うモニターへ移したときに、Windowsの仮想化で
///          ウィンドウサイズがずれないようにする。古いWindowsでも
///          起動できるよう、関数は実行時に解決する。
void EnablePerMonitorDpiAwareness()
{
    using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
    const HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 == nullptr) {
        return;
    }
    const auto setAwareness = reinterpret_cast<SetProcessDpiAwarenessContextFn>(
        GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
    if (setAwareness == nullptr) {
        return;
    }
    // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 の値。
    setAwareness(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)));
}

/// @brief カーソルがあるモニター全体を覆うフルスクリーン表示にする。
/// @details 排他フルスクリーンは起動時のモニター解像度に固定され、
///          Windows+Shift+矢印で別のモニターへ移しても比率が合わない。
///          そのため枠なしウィンドウでモニター全体を覆い、移動先の
///          モニターに合わせて表示サイズを追従させる。
void ConfigureFullscreenDisplay()
{
    RECT monitorRect{0, 0, GetSystemMetrics(SM_CXSCREEN),
                     GetSystemMetrics(SM_CYSCREEN)};

    POINT cursorPosition{};
    if (GetCursorPos(&cursorPosition) != FALSE) {
        const HMONITOR monitor =
            MonitorFromPoint(cursorPosition, MONITOR_DEFAULTTONEAREST);
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        if (GetMonitorInfo(monitor, &monitorInfo) != FALSE) {
            monitorRect = monitorInfo.rcMonitor;
        }
    }

    ChangeWindowMode(TRUE);
    SetWindowStyleMode(2); // 枠なし。
    SetGraphMode(monitorRect.right - monitorRect.left,
                 monitorRect.bottom - monitorRect.top, 32);
    // ウィンドウ拡大率は等倍に固定する。拡大率が掛かったままだと、
    // 描画サイズはモニターと同じでもウィンドウだけがモニターより
    // 大きくなり、画面からはみ出してしまう。
    SetWindowSizeExtendRate(1.0);
    SetWindowInitPosition(monitorRect.left, monitorRect.top);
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
        EnablePerMonitorDpiAwareness();
        ConfigureFullscreenDisplay();
    } else {
        // ChangeWindowMode を先に呼ぶ。後から呼ぶと解像度設定が
        // 巻き戻り、ウィンドウモードにならないことがある。
        ChangeWindowMode(TRUE);
        SetGraphMode(display.width, display.height, 32);
    }
    // フレームレートはFrameLimiterが60fpsでそろえる。垂直同期を
    // 待つと、ScreenFlipの待ち時間がモニターのリフレッシュレート
    // （60Hz/120Hz/144Hz等）で変わり、二重待ちで間隔が乱れるため
    // 待たない。枠なしウィンドウ表示ではWindowsの合成が表示を
    // そろえるため、画面の裂けも出にくい。
    if (!isModelPreview) {
        SetWaitVSyncFlag(FALSE);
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
        application.Run(isTuningPreview, isAnimationPreview,
                        displayOptions.isFullscreen);
    }
    DxLib_End();
    return 0;
}
