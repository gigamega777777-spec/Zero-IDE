// log.h — диагностический журнал Zero IDE.
// Пишет в ZeroIDE.log рядом с exe (если каталог доступен для записи),
// иначе в %TEMP%\ZeroIDE.log. UTF-8 с BOM, потокобезопасно.
// В шапке есть идентификатор сборки, путь exe и путь лога — по ним
// однозначно проверяется, какая сборка запущена и куда пишутся строки.
#pragma once

#include <windows.h>

#include <stdio.h>
#include <wchar.h>
#include <cwchar>

#include <cstdarg>
#include <mutex>
#include <string>

#if defined(__has_include)
#if __has_include("build_id.h")
#include "build_id.h"
#else
#define ZERO_IDE_BUILD_ID_HEADER_MISSING 1
#endif
#else
#define ZERO_IDE_BUILD_ID_HEADER_MISSING 1
#endif

namespace Giga::Diag {

#ifdef ZERO_IDE_BUILD_ID_HEADER_MISSING
inline constexpr wchar_t kBuildId[] = L"zeroide-dev";
#endif

namespace {

std::wstring ExeDirLogPath()
{
    wchar_t exePath[MAX_PATH] = {};
    const DWORD n = ::GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return L"";
    }
    std::wstring dir(exePath, n);
    const auto slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return L"";
    }
    dir.resize(slash + 1);
    return dir + L"ZeroIDE.log";
}

std::wstring TempLogPath()
{
    wchar_t temp[MAX_PATH] = {};
    const DWORD n = ::GetTempPathW(MAX_PATH, temp);
    if (n == 0 || n >= MAX_PATH) {
        return L"ZeroIDE.log";
    }
    return std::wstring(temp) + L"ZeroIDE.log";
}

bool CanAppend(const std::wstring& path)
{
    if (path.empty()) {
        return false;
    }
    HANDLE h = ::CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    ::CloseHandle(h);
    return true;
}

std::wstring MakeLine(const wchar_t* msg)
{
    SYSTEMTIME st{};
    ::GetLocalTime(&st);

    wchar_t line[1400] = {};
    _snwprintf_s(line, sizeof(line) / sizeof(line[0]), _TRUNCATE,
                 L"[%04u-%02u-%02d %02u:%02u:%02u] %s\r\n",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
    return line;
}

std::string ToUtf8(const std::wstring& text)
{
    if (text.empty()) {
        return std::string();
    }
    const int len = static_cast<int>(text.size());
    const int needed = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), len,
                                            nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return std::string();
    }
    std::string utf8(static_cast<std::size_t>(needed), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), len, utf8.data(), needed, nullptr, nullptr);
    return utf8;
}

bool AppendUtf8(const std::wstring& path, const std::string& utf8, DWORD* lastError)
{
    if (path.empty()) {
        if (lastError != nullptr) {
            *lastError = ERROR_INVALID_PARAMETER;
        }
        return false;
    }

    HANDLE h = ::CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (lastError != nullptr) {
            *lastError = ::GetLastError();
        }
        return false;
    }

    bool ok = true;
    DWORD written = 0;
    LARGE_INTEGER size{};
    if (::GetFileSizeEx(h, &size) && size.QuadPart == 0) {
        const char bom[] = {'\xEF', '\xBB', '\xBF'};
        ok = ::WriteFile(h, bom, sizeof(bom), &written, nullptr) != 0 &&
             written == sizeof(bom);
    }
    if (ok) {
        ok = ::WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr) != 0 &&
             written == utf8.size();
    }
    if (!ok && lastError != nullptr) {
        *lastError = ::GetLastError();
    }
    ::CloseHandle(h);
    return ok;
}

const std::wstring& ActiveLogPath()
{
    static const std::wstring path = [] {
        std::wstring result;
        const std::wstring exePath = ExeDirLogPath();
        if (CanAppend(exePath)) {
            result = exePath;
        }
        if (result.empty()) {
            const std::wstring tmp = TempLogPath();
            if (CanAppend(tmp)) {
                result = tmp;
            }
        }
        if (result.empty()) {
            result = TempLogPath();
        }
        return result;
    }();
    return path;
}

} // namespace

inline std::wstring LogPath()
{
    return ActiveLogPath();
}

// Пишет шапку: сборка, путь exe, путь лога. Если записать не удалось —
// показывает диалог с путём и кодом ошибки, чтобы проблема не была невидимой.
inline void LogInit()
{
    const std::wstring path = ActiveLogPath();
    if (path.empty()) {
        return;
    }

    wchar_t exePath[MAX_PATH] = {};
    ::GetModuleFileNameW(nullptr, exePath, MAX_PATH);

    wchar_t msg[1400] = {};
    _snwprintf_s(msg, sizeof(msg) / sizeof(msg[0]), _TRUNCATE,
                 L"log: build=%s exe=%s log=%s",
                 kBuildId, exePath, path.c_str());

    DWORD error = 0;
    if (!AppendUtf8(path, ToUtf8(MakeLine(msg)), &error)) {
        wchar_t box[1600] = {};
        _snwprintf_s(box, sizeof(box) / sizeof(box[0]), _TRUNCATE,
                     L"Не удалось записать журнал:\n%s\n\nКод ошибки: %lu\n\n"
                     L"Запустите Zero IDE из папки, где есть право на запись "
                     L"(например, распакуйте zip в пользовательский каталог, "
                     L"а не в Program Files).",
                     path.c_str(), static_cast<unsigned long>(error));
        ::MessageBoxW(nullptr, box, L"Zero IDE — журнал", MB_OK | MB_ICONERROR);
    }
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

    const std::wstring path = ActiveLogPath();
    DWORD error = 0;
    if (!AppendUtf8(path, ToUtf8(MakeLine(msg)), &error)) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            wchar_t dbg[1400] = {};
            _snwprintf_s(dbg, sizeof(dbg) / sizeof(dbg[0]), _TRUNCATE,
                         L"Zero IDE: не удалось записать журнал (%lu): %s\n",
                         static_cast<unsigned long>(error), path.c_str());
            ::OutputDebugStringW(dbg);
        }
    }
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

struct TopLevelStats {
    DWORD selfPid;
    int zeroIdeMainWindows;
};

inline BOOL CALLBACK LogTopLevelProc(HWND hwnd, LPARAM lParam)
{
    auto* stats = reinterpret_cast<TopLevelStats*>(lParam);
    wchar_t className[128] = {};
    ::GetClassNameW(hwnd, className, sizeof(className) / sizeof(className[0]));

    // Слушаем только главные окна Zero IDE: это и есть признак второго
    // экземпляра/лишнего top-level окна. Другие окна (Explorer, оболочки)
    // не засоряют журнал.
    if (std::wcscmp(className, L"ZeroIDE.MainWindow") != 0) {
        return TRUE;
    }

    wchar_t title[256] = {};
    ::GetWindowTextW(hwnd, title, sizeof(title) / sizeof(title[0]));

    DWORD pid = 0;
    const DWORD tid = ::GetWindowThreadProcessId(hwnd, &pid);
    RECT rc{};
    ::GetWindowRect(hwnd, &rc);
    const HWND owner = ::GetWindow(hwnd, GW_OWNER);
    const bool visible = ::IsWindowVisible(hwnd) != 0;
    ++stats->zeroIdeMainWindows;

    LogLine(L"  top hwnd=%llu pid=%lu tid=%lu visible=%d owner=%llu class=%s title=%s rect=(%ld,%ld,%ld,%ld)",
            static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(hwnd)),
            static_cast<unsigned long>(pid),
            static_cast<unsigned long>(tid),
            visible ? 1 : 0,
            static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(owner)),
            className, title,
            static_cast<long>(rc.left), static_cast<long>(rc.top),
            static_cast<long>(rc.right), static_cast<long>(rc.bottom));
    return TRUE;
}

// Ловит случай второго экземпляра/второго окна: в логе будет видно,
// сколько top-level Zero IDE.MainWindow существует и кто ещё на экране.
inline void LogTopLevelWindows(const wchar_t* label)
{
    LogLine(L"top(%s):", label);
    TopLevelStats stats{::GetCurrentProcessId(), 0};
    ::EnumWindows(LogTopLevelProc, reinterpret_cast<LPARAM>(&stats));
    LogLine(L"top(%s): zero-ide-main-windows=%d self-pid=%lu",
            label, stats.zeroIdeMainWindows, static_cast<unsigned long>(stats.selfPid));
}

} // namespace Giga::Diag