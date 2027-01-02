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

// Минимальный VT-экран: конвертирует поток ANSI/VT из ConPTY в текст,
// который можно показать в EDIT. Поддерживает печать, переносы, курсор,
// стирание строк/экрана и базовые CSI-последовательности. Цвета/полноэкранные
// TUIs не эмулируются — это сознательное ограничение минималистичного клиента.
class VtScreen {
public:
    static constexpr int kMaxCols = 400;
    static constexpr int kMaxRows = 200;

    VtScreen();

    void SetSize(int cols, int rows);
    void Feed(const std::wstring& text);
    void Render(std::wstring& out) const;
    void RenderTail(std::wstring& out, std::size_t maxChars) const;
    // Локальное эхо, если ConPTY не вернул своё (вставляется в текущую позицию курсора).
    void Echo(const std::wstring& text) {
        for (wchar_t c : text) Put(c);
    }

private:
    void Put(wchar_t ch);
    void Newline();
    void ScrollUp();
    void HandleEscape(const std::wstring& text, std::size_t& i);
    void HandleCsi(const std::wstring& text, std::size_t& i);
    void ApplyCsi(bool privateMode, const std::vector<int>& params, wchar_t final);
    void EraseDisplay(int mode);
    void EraseLine(int mode);
    static int Arg(const std::vector<int>& params, int index, int defaultValue);
    static int Clamp(int value, int low, int high);

    int cols_ = 120;
    int rows_ = 30;
    std::vector<wchar_t> cells_;
    int curRow_ = 0;
    int curCol_ = 0;
};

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

    // Диагностика/смоук: текст в EDIT и содержимое VT-экрана.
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
    std::string EncodeChar(WPARAM ch);

    HWND parent_ = nullptr;
    HINSTANCE inst_ = nullptr;
    HWND edit_ = nullptr;
    PtySession pty_;
    std::mutex mu_;
    std::string pending_; // неполный поток UTF-8 (ожидание хвостового кодюинта)
    mutable std::mutex transcriptMu_;
    std::wstring transcript_; // для selftest/диагностики
    VtScreen screen_; // отрисованный VT-экран (без ANSI-мусора в EDIT)
    int cols_ = 0;
    int rows_ = 0;
    LRESULT oldProc_ = 0;
    HFONT font_ = nullptr;
    bool visible_ = false;

    std::atomic<unsigned long long> outputBytes_{0};
    bool watchdogStarted_ = false;
    int watchdogAttempts_ = 0;
    static constexpr UINT_PTR kWatchdogTimer = 1;
    static constexpr UINT kWatchdogMs = 8000;
    // Локальное эхо: если за kEchoMs ConPTY не прислал вывод, рисуем ввод сами.
    std::wstring pendingEcho_;
    unsigned long long echoOutputBytes_ = 0;
    static constexpr UINT_PTR kEchoTimer = 2;
    static constexpr UINT kEchoMs = 500;

    static constexpr UINT WM_TERM_DATA = WM_APP + 1;
};

} // namespace Giga::Terminal
