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
    if (setAwareness(reinterpret_cast<HANDLE>(
            static_cast<INT_PTR>(-4))) != FALSE) {
        return;
    }
    // マニフェスト等で既にDPI認識が決まっている場合は失敗する。
    // その場合でもシステムDPI認識だけは試み、表示倍率の仮想化で
    // ウィンドウ矩形と描画サイズがずれる状態を避ける。
    SetProcessDPIAware();
}

/// @brief 作業フォルダを実行ファイルのあるフォルダへ合わせる。
/// @details ショートカットや別の作業フォルダから起動されても、
///          config・assets・shaders の相対パスが配布フォルダ基準で
///          解決できるようにする。絶対パスへ変換して開く経路では、
///          インストール先に日本語が含まれると文字コード変換で
///          失敗することがあるため、相対パスのまま開ける形を保つ。
void AlignCurrentDirectoryWithExecutable()
{
    wchar_t buffer[32768]{};
    const DWORD length = GetModuleFileNameW(
        nullptr, buffer, static_cast<DWORD>(sizeof(buffer) /
                                             sizeof(buffer[0])));
    if (length == 0 || length >= sizeof(buffer) / sizeof(buffer[0])) {
        return;
    }
    wchar_t* separator = nullptr;
    for (wchar_t* cursor = buffer; *cursor != L'\0'; ++cursor) {
        if (*cursor == L'\\' || *cursor == L'/') {
            separator = cursor;
        }
    }
    if (separator == nullptr || separator == buffer) {
        return;
    }
    *separator = L'\0';
    SetCurrentDirectoryW(buffer);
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
        EnablePerMonitorDpiAwareness();
        // ChangeWindowMode を先に呼ぶ。後から呼ぶと解像度設定が
        // 巻き戻り、ウィンドウモードにならないことがある。
        ChangeWindowMode(TRUE);
        SetGraphMode(display.width, display.height, 32);
        // 表示倍率の高い機体でウィンドウだけが描画サイズより
        // 大きくなり、画面からはみ出さないよう等倍に固定する。
        SetWindowSizeExtendRate(1.0);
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
    // 画面モード変更（モニター移動時の解像度合わせ直し）で、
    // 読み込み済みの画像・フォント・モデルをリセットさせない。
    // 以前はEffekseer初期化の成功時にだけ設定していたため、
    // エフェクト未設定の配布構成では一度も効かず、解像度の違う
    // モニターへ移した瞬間にタイトルUI等のハンドルが無効になって
    // 消えていた。初期化直後、リソースを読む前に無条件で設定する。
    SetChangeScreenModeGraphicsSystemResetFlag(FALSE);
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
    if (!isModelPreview && !isModelMeshExport) {
        // プレビュー生成は呼び出し側が渡すパスを基準にするため除く。
        AlignCurrentDirectoryWithExecutable();
    }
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
