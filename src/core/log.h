// log.h — минимальный журнал диагностики Zero IDE.
// Пишет в %TEMP%\ZeroIDE.log (UTF-8 с BOM), потокобезопасно.
// Используется для разбора рантайм-происшествий (терминал, раскладка, шрифт).
#pragma once

#include <windows.h>

#include <stdio.h>
#include <wchar.h>

#include <cstdarg>
#include <mutex>
#include <string>

namespace Giga::Diag {

inline std::wstring LogPath()
{
    wchar_t temp[MAX_PATH] = {};
    const DWORD n = ::GetTempPathW(MAX_PATH, temp);
    if (n == 0 || n >= MAX_PATH) {
        return L"ZeroIDE.log";
    }
    return std::wstring(temp) + L"ZeroIDE.log";
}

inline void LogLine(const wchar_t* fmt, ...)
{
    static std::mutex mu;
    std::lock_guard<std::mutex> lock(mu);

    wchar_t msg[1024] = {};
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(msg, sizeof(msg) / sizeof(msg[0]), _TRUNCATE, fmt, args);
    va_end(args);

    SYSTEMTIME st{};
    ::GetLocalTime(&st);

    wchar_t line[1200] = {};
    _vsnwprintf_s(line, sizeof(line) / sizeof(line[0]), _TRUNCATE,
                  L"[%04u-%02u-%02d %02u:%02u:%02u] %s\r\n",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);

    const int len = static_cast<int>(wcslen(line));
    int utf8Len = 0;
    ::WideCharToMultiByte(CP_UTF8, 0, line, len, nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<std::size_t>(utf8Len), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, line, len, utf8.data(), utf8Len, nullptr, nullptr);

    const std::wstring path = LogPath();
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    const bool fresh = (attrs == INVALID_FILE_ATTRIBUTES) ||
                       ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);

    HANDLE h = ::CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    if (fresh) {
        const char bom[] = {'\xEF', '\xBB', '\xBF'};
        DWORD written = 0;
        ::WriteFile(h, bom, sizeof(bom), &written, nullptr);
    }
    DWORD written = 0;
    ::WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    ::CloseHandle(h);
}

inline BOOL CALLBACK LogChildProc(HWND child, LPARAM)
{
    wchar_t className[128] = {};
    wchar_t title[128] = {};
    ::GetClassNameW(child, className, sizeof(className) / sizeof(className[0]));
    ::GetWindowTextW(child, title, sizeof(title) / sizeof(title[0]));

    RECT rc{};
    ::GetWindowRect(child, &rc);

    LogLine(L"  child hwnd=%llu class=%s rect=(%ld,%ld,%ld,%ld) title=%s",
            static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(child)),
            className, rc.left, rc.top, rc.right, rc.bottom, title);
    return TRUE;
}

inline void LogChildren(HWND parent, const wchar_t* label)
{
    LogLine(L"children(%s):", label);
    EnumChildWindows(parent, LogChildProc, 0);
}

} // namespace Giga::Diag