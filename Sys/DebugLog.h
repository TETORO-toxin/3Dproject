/// @file DebugLog.h
/// @brief デバッグビルドでのみ有効になる簡易ログ出力。

#pragma once

#if defined(_DEBUG) && defined(_WIN32)
#include <cstdarg>
#include <cstdio>
#include <Windows.h>
#endif

namespace DebugLog {

/// @brief デバッグ出力へ1行書き出す。リリースビルドでは何もしない。
/// @note ファイルへの書き込みは行わない。毎フレーム呼ばれる場所でも
///       I/O待ちでフレームレートを落とさないためである。
inline void Write(const char* format, ...)
{
#if defined(_DEBUG) && defined(_WIN32)
    char buffer[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    OutputDebugStringA(buffer);
#else
    (void)format;
#endif
}

} // namespace DebugLog
