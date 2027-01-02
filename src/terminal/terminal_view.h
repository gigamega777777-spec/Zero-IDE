// terminal_view.h — встроенный терминал: EDIT-контроль + ConPTY сессия.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <string>
#include <mutex>

#include "pty_session.h"

#include <vector>

namespace Giga::Terminal {

class TerminalView {
public:
    TerminalView(HWND parent, HINSTANCE inst);
    ~TerminalView();

    HWND Handle() const noexcept { return edit_; }

    // Запускает powershell.exe в псевдоконсоли.
    bool Start();

    void SetVisible(bool visible);
    bool IsVisible() const noexcept { return visible_; }

    // Для selftest: есть ли вывод и содержит ли транскрипт подстроку.
    bool HasOutput() const noexcept { return outputBytes_.load() > 0; }
    bool Contains(const wchar_t* needle) const;
    bool ContainsLine(const wchar_t* line) const;
    bool ContainsSanitized(const wchar_t* needle) const;
    void TerminalTailSanitized(wchar_t* buf, int cch) const;
    bool SendText(const std::wstring& text);

    // Пересчёт размеров в символы и ResizePseudoConsole.
    void ResizeTerminal();

    // Диагностика/смоук: текст в EDIT и содержимое вывода.
    int TextLength() const;
    bool ScreenContains(const wchar_t* needle) const;
    void ScreenTail(std::wstring& out, std::size_t maxChars) const;
    bool IsFocused() const;
    bool Focus();

private:
    static LRESULT CALLBACK SubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                         DWORD_PTR, DWORD_PTR);
    LRESULT HandleMsg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool StartPty();
    void AppendDiagnostic(const wchar_t* text);
    void AppendOutput(const char* data, std::size_t size);
    void DrainOutput();
    void RenderToEdit();
    // Инкрементально убирает ANSI-последовательности, не разрывая их на границе чанков.
    std::wstring StripAnsiIncremental(const std::wstring& in);
    std::string EncodeChar(WPARAM ch);

    HWND parent_ = nullptr;
    HINSTANCE inst_ = nullptr;
    HWND edit_ = nullptr;
    PtySession pty_;
    mutable std::mutex mu_;
    std::string pending_; // неполный поток UTF-8 (ожидание хвостового кодюинта)
    int ansiState_ = 0; // 0 обычный текст, 1 ESC, 2 CSI, 3 OSC
    std::wstring ansiPending_; // недописанная escape-последовательность
    std::wstring transcript_; // для selftest/диагностики
    std::wstring outputText_; // накопленный вывод (ANSI убран, простой текст)
    int cols_ = 0;
    int rows_ = 0;
    LRESULT oldProc_ = 0;
    HFONT font_ = nullptr;
    bool visible_ = false;

    std::atomic<unsigned long long> outputBytes_{0};
    bool watchdogStarted_ = false;
    int watchdogAttempts_ = 0;
    std::wstring pendingEcho_; // ввод, ждущий локального эха, если ConPTY его не вернул
    unsigned long long echoOutputBytes_ = 0;
    static constexpr UINT_PTR kWatchdogTimer = 1;
    static constexpr UINT_PTR kEchoTimer = 2;
    static constexpr UINT kWatchdogMs = 8000;
    static constexpr UINT kEchoMs = 300;

    static constexpr UINT WM_TERM_DATA = WM_APP + 1;
};

} // namespace Giga::Terminal