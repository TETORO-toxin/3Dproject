/// @file DebugLog.h
/// @brief デバッグビルドでのみ有効になる簡易ログ出力。

#pragma once

#if defined(_DEBUG) && defined(_WIN32)
#include <cstdarg>
#include <cstdio>
#include <Windows.h>
#endif

namespace DebugLog {

/// @brief デバッグ出力と debug_log.txt へ1行書き出す。
/// @note リリースビルドでは何もしない。毎フレーム呼ばれる場所では使わず、
///       シーン遷移や読み込みなど、落ちた場所を特定したい段階で使う。
///       ファイルは追記してすぐ閉じるため、異常終了時も直前まで残る。
inline void Write(const char* format, ...)
{
#if defined(_DEBUG) && defined(_WIN32)
    char buffer[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    OutputDebugStringA(buffer);
    std::FILE* file = nullptr;
    if (fopen_s(&file, "debug_log.txt", "a") == 0 && file != nullptr) {
        std::fputs(buffer, file);
        std::fflush(file);
        std::fclose(file);
    }
#else
    (void)format;
#endif
}

} // namespace DebugLog
