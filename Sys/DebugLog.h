/// @file DebugLog.h
/// @brief 段階確認用の簡易ログ出力。

#pragma once

#if defined(_WIN32)
#include <cstdarg>
#include <cstdio>
#include <Windows.h>
#endif

namespace DebugLog {

/// @brief デバッグ出力と debug_log.txt へ1行書き出す。
/// @note 毎フレーム呼ばれる場所では使わず、
///       シーン遷移や読み込みなど、落ちた場所を特定したい段階で使う。
///       ファイルは開いたまま保持し、1行ごとにfflushする。出現時の
///       ように短時間へ集中するログで、開閉の繰り返しが固まりの
///       原因にならないようにするためである。異常終了時も、直前の
///       行まではOSへ渡っている。
inline void Write(const char* format, ...)
{
#if defined(_WIN32)
    char buffer[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    OutputDebugStringA(buffer);
    static std::FILE* file = nullptr;
    static bool isOpenFailed = false;
    if (file == nullptr && !isOpenFailed) {
        if (fopen_s(&file, "debug_log.txt", "a") != 0) {
            file = nullptr;
            isOpenFailed = true;
        }
    }
    if (file != nullptr) {
        std::fputs(buffer, file);
        std::fflush(file);
    }
#else
    (void)format;
#endif
}

} // namespace DebugLog
