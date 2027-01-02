// terminal_view.cpp — реализация встроенного терминала (EDIT + ConPTY).
#include "terminal_view.h"

#include "core/log.h"
#include "core/fonts.h"

using Giga::Diag::LogLine;

#include <commctrl.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace Giga::Terminal {

namespace {

std::wstring ResolvePowerShellExe()
{
    wchar_t path[MAX_PATH] = {};
    const DWORD n = ::SearchPathW(nullptr, L"powershell.exe", L".exe", MAX_PATH, path, nullptr);
    if (n > 0 && n < MAX_PATH) {
        return std::wstring(path);
    }
    wchar_t sysDir[MAX_PATH] = {};
    if (::GetSystemDirectoryW(sysDir, MAX_PATH) > 0) {
        return std::wstring(sysDir) + L"\\powershell.exe";
    }
    return L"powershell.exe";
}

std::string Utf8FromWchar(WPARAM ch)
{
    if (ch == 0) return std::string();
    if (ch < 0x80) return std::string(1, static_cast<char>(ch));
    std::string out;
    unsigned cp = static_cast<unsigned>(ch);
    if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    return out;
}

std::wstring StripAnsiSequences(const std::wstring& text)
{
    std::wstring out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != L'\033') {
            out.push_back(text[i]);
            continue;
        }
        if (i + 1 >= text.size()) {
            break;
        }
        if (text[i + 1] == L']') {
            i += 2;
            while (i < text.size()) {
                if (text[i] == L'\a') { ++i; break; }
                if (text[i] == L'\033' && i + 1 < text.size() && text[i + 1] == L'\\') { i += 2; break; }
                ++i;
            }
            continue;
        }
        if (text[i + 1] == L'[') {
            i += 2;
            while (i < text.size()) {
                const wchar_t c = text[i];
                if (c >= 0x40 && c <= 0x7E) { ++i; break; }
                ++i;
            }
            continue;
        }
        ++i;
    }
    return out;
}

// Инкрементально убирает ANSI-последовательности, не разрывая их на границе чанков.
std::wstring TerminalView::StripAnsiIncremental(const std::wstring& in)
{
    if (in.empty()) return {};
    // Если последовательность продолжается с прошлого чанка, её начало — в начале data.
    std::wstring data = ansiPending_ + in;
    std::wstring out;
    out.reserve(data.size());
    std::size_t seqStart = 0;
    std::size_t i = 0;
    while (i < data.size()) {
        const wchar_t c = data[i];
        switch (ansiState_) {
        case 0: // обычный текст
            if (c == L'\033') {
                seqStart = i;
                ansiState_ = 1;
                ++i;
            } else {
                out.push_back(c);
                ++i;
            }
            break;
        case 1: // ESC
            if (c == L'[') {
                ansiState_ = 2;
                ++i;
            } else if (c == L']') {
                ansiState_ = 3;
                ++i;
            } else if (c == L'\033') {
                ++i;
            } else {
                // Не escape-последовательность: возвращаем ESC и символ как текст.
                ansiState_ = 0;
                out.push_back(L'\033');
                out.push_back(c);
                ++i;
            }
            break;
        case 2: // CSI: параметры/интермедиаты, затем финальный байт 0x40–0x7E
            if (c >= 0x40 && c <= 0x7E) {
                ansiState_ = 0;
                ++i;
            } else {
                ++i;
            }
            break;
        default: { // OSC: до BEL или ST (ESC \)
            if (c == L'\a') {
                ansiState_ = 0;
                ++i;
            } else if (c == L'\033' && i + 1 < data.size() && data[i + 1] == L'\\') {
                ansiState_ = 0;
                i += 2;
            } else {
                ++i;
            }
            break;
        }
        }
    }
    if (ansiState_ != 0) {
        // Оставляем неполную последовательность для следующего чанка.
        ansiPending_ = data.substr(seqStart);
    } else {
        ansiPending_.clear();
    }
    return out;
}

} // namespace

TerminalView::TerminalView(HWND parent, HINSTANCE inst)
    : parent_(parent), inst_(inst)
{
}

TerminalView::~TerminalView()
{
    if (edit_ != nullptr) {
        ::KillTimer(edit_, kWatchdogTimer);
    }
    pty_.Stop();
    if (edit_ != nullptr) {
        ::DestroyWindow(edit_);
        edit_ = nullptr;
    }
    if (font_ != nullptr) {
        ::DeleteObject(font_);
        font_ = nullptr;
    }
}

bool TerminalView::Start()
{
    if (edit_ != nullptr) return true;

    edit_ = ::CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VSCROLL | WS_HSCROLL | WS_CLIPSIBLINGS |
            ES_MULTILINE | ES_AUTOVSCROLL | WS_TABSTOP | ES_READONLY,
        0, 0, 0, 0,
        parent_, nullptr, inst_, this);
    if (edit_ == nullptr) {
        LogLine(L"terminal: EDIT creation failed");
        return false;
    }

    ::SetWindowLongPtrW(edit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    if (visible_) {
        ::ShowWindow(edit_, SW_SHOW);
    }

    font_ = ::CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, FIXED_PITCH, L"JetBrains Mono");
    if (font_ != nullptr) {
        ::SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
        LogLine(Diag::FontFamilyAvailable(L"JetBrains Mono")
                    ? L"terminal: font JetBrains Mono registered"
                    : L"terminal: JetBrains Mono unavailable, fallback font");
    } else {
        LogLine(L"terminal: CreateFontW(JetBrains Mono) failed");
    }

    ::SetWindowSubclass(edit_, &TerminalView::SubclassProc, 1, 0);

    const bool ok = StartPty();
    if (ok && edit_ != nullptr) {
        ResizeTerminal();
    }
    return ok;
}

bool TerminalView::StartPty()
{
    const std::wstring exe = ResolvePowerShellExe();
    const std::wstring cmdLine = exe + L" -NoLogo";
    LogLine(L"terminal: pty exe=%s", exe.c_str());
    const bool ok = pty_.Start(exe, cmdLine, L"", [this](const char* data, std::size_t size) {
        AppendOutput(data, size);
    });
    LogLine(ok ? L"terminal: pty StartPty ok" : L"terminal: pty StartPty failed");
    return ok;
}

bool TerminalView::Contains(const wchar_t* needle) const
{
    if (needle == nullptr) return false;
    std::lock_guard<std::mutex> lock(mu_);
    return transcript_.find(needle) != std::wstring::npos;
}

bool TerminalView::ContainsLine(const wchar_t* line) const
{
    if (line == nullptr) return false;
    std::lock_guard<std::mutex> lock(mu_);
    std::wstring clean = StripAnsiSequences(transcript_);
    std::size_t pos = 0;
    while (pos <= clean.size()) {
        std::size_t end = clean.find(L'\n', pos);
        std::wstring current = clean.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos);
        if (!current.empty() && current.back() == L'\r') current.pop_back();
        if (current == line) return true;
        if (end == std::wstring::npos) break;
        pos = end + 1;
    }
    return false;
}

bool TerminalView::ContainsSanitized(const wchar_t* needle) const
{
    if (needle == nullptr) return false;
    std::lock_guard<std::mutex> lock(mu_);
    return StripAnsiSequences(transcript_).find(needle) != std::wstring::npos;
}

void TerminalView::TerminalTailSanitized(wchar_t* buf, int cch) const
{
    if (buf == nullptr || cch <= 0) return;
    buf[0] = L'\0';
    std::lock_guard<std::mutex> lock(mu_);
    std::wstring clean = StripAnsiSequences(transcript_);
    if (clean.size() > static_cast<std::size_t>(cch - 1)) {
        clean.erase(0, clean.size() - static_cast<std::size_t>(cch - 1));
    }
    for (std::size_t i = 0; i < clean.size(); ++i) buf[i] = clean[i];
    buf[clean.size()] = L'\0';
}

bool TerminalView::SendText(const std::wstring& text)
{
    if (edit_ == nullptr || !pty_.IsRunning()) return false;
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return false;
    std::string utf8(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), n, nullptr, nullptr);
    pty_.Write(utf8);
    return true;
}

void TerminalView::AppendDiagnostic(const wchar_t* text)
{
    LogLine(L"terminal: diagnostic: %s", text);
    std::lock_guard<std::mutex> lock(mu_);
    outputText_ += text;
    transcript_ += text;
    if (edit_ != nullptr) ::PostMessageW(edit_, WM_TERM_DATA, 0, 0);
}

int TerminalView::TextLength() const
{
    std::lock_guard<std::mutex> lock(mu_);
    return static_cast<int>(outputText_.size());
}

bool TerminalView::ScreenContains(const wchar_t* needle) const
{
    if (needle == nullptr) return false;
    std::lock_guard<std::mutex> lock(mu_);
    return outputText_.find(needle) != std::wstring::npos;
}

void TerminalView::ScreenTail(std::wstring& out, std::size_t maxChars) const
{
    std::lock_guard<std::mutex> lock(mu_);
    if (outputText_.size() <= maxChars) {
        out = outputText_;
    } else {
        out = outputText_.substr(outputText_.size() - maxChars);
    }
}

bool TerminalView::IsFocused() const
{
    return edit_ != nullptr && ::GetFocus() == edit_;
}

bool TerminalView::Focus()
{
    if (edit_ == nullptr || !::IsWindow(edit_) || !::IsWindowVisible(edit_)) return false;
    ::SetWindowPos(edit_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (::GetFocus() != edit_) {
        ::SetForegroundWindow(parent_);
        ::SetFocus(edit_);
    }
    return ::GetFocus() == edit_;
}

void TerminalView::RenderToEdit()
{
    if (edit_ == nullptr) return;
    std::wstring text;
    {
        std::lock_guard<std::mutex> lock(mu_);
        text = outputText_;
    }
    if (text.empty()) return;
    ::SetWindowTextW(edit_, text.c_str());
    ::SendMessageW(edit_, EM_SETSEL, static_cast<WPARAM>(text.size()), static_cast<LPARAM>(text.size()));
    ::SendMessageW(edit_, EM_SCROLLCARET, 0, 0);
}

void TerminalView::AppendOutput(const char* data, std::size_t size)
{
    outputBytes_.fetch_add(static_cast<unsigned long long>(size), std::memory_order_relaxed);
    // Инкрементально декодируем UTF-8: хвостовой кодюинт ждём в pending_,
    // а escape-последовательности — в ansiPending_/ansiState_ (StripAnsiIncremental).
    std::string bytes = pending_;
    bytes.append(data, size);
    std::size_t complete = 0;
    while (complete < bytes.size()) {
        const unsigned char c = static_cast<unsigned char>(bytes[complete]);
        int extra = 0;
        if (c < 0x80) {
            ++complete;
            continue;
        }
        if ((c & 0xE0) == 0xC0) extra = 1;
        else if ((c & 0xF0) == 0xE0) extra = 2;
        else if ((c & 0xF8) == 0xF0) extra = 3;
        else {
            ++complete; // бинарный мусор: MultiByteToWideChar заменит его на U+FFFD
            continue;
        }
        if (complete + static_cast<std::size_t>(extra) >= bytes.size()) break;
        bool okCont = true;
        for (int k = 1; k <= extra; ++k) {
            if ((static_cast<unsigned char>(bytes[complete + static_cast<std::size_t>(k)]) & 0xC0) != 0x80) {
                okCont = false;
                break;
            }
        }
        if (!okCont) {
            ++complete;
            continue;
        }
        complete += static_cast<std::size_t>(extra) + 1;
    }
    const std::string completeBytes = bytes.substr(0, complete);
    pending_ = bytes.substr(complete);

    const int wlen = ::MultiByteToWideChar(
        CP_UTF8, 0, completeBytes.data(), static_cast<int>(completeBytes.size()), nullptr, 0);
    if (wlen <= 0) return;
    std::wstring wide(static_cast<std::size_t>(wlen), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, completeBytes.data(),
                          static_cast<int>(completeBytes.size()), wide.data(), wlen);
    const std::wstring clean = StripAnsiIncremental(wide);
    {
        std::lock_guard<std::mutex> lock(mu_);
        outputText_ += clean;
        transcript_ += wide;
        if (transcript_.size() > 4u * 1024u * 1024u) {
            transcript_.erase(0, 1024u * 1024u);
        }
    }
    if (edit_ != nullptr) {
        ::PostMessageW(edit_, WM_TERM_DATA, 0, 0);
    }
    static int logged = 0;
    if (logged < 20) {
        ++logged;
        LogLine(L"terminal: append %lu bytes (clean=%llu) total=%llu", static_cast<unsigned long>(size),
                static_cast<unsigned long long>(clean.size()), outputBytes_.load());
    }
}

void TerminalView::DrainOutput()
{
    // В упрощённом подходе AppendOutput уже сделал всю работу; здесь только
    // перерисовка и диагностика.
    RenderToEdit();
    static int logged = 0;
    if (logged < 20) {
        ++logged;
        LogLine(L"terminal: edit len=%d visible=%d", TextLength(), ::IsWindowVisible(edit_) ? 1 : 0);
    }
}

LRESULT CALLBACK TerminalView::SubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                           DWORD_PTR, DWORD_PTR)
{
    auto* self = reinterpret_cast<TerminalView*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr && msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<TerminalView*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self == nullptr) return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->HandleMsg(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK TerminalView::HandleMsg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_TERM_DATA) {
        DrainOutput();
        return 0;
    }
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        ::SetFocus(hwnd);
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_TIMER && wParam == kWatchdogTimer) {
        if (edit_ == nullptr) return 0;
        const unsigned long long out = outputBytes_.load();
        const int len = TextLength();
        if (out == 0) {
            if (watchdogAttempts_ < 1) {
                ++watchdogAttempts_;
                LogLine(L"terminal: no output after %u ms, restarting pty (attempt %d)", kWatchdogMs, watchdogAttempts_);
                StartPty();
                ::SetTimer(edit_, kWatchdogTimer, kWatchdogMs, nullptr);
            } else {
                LogLine(L"terminal: no output after restart; showing diagnostic");
                AppendDiagnostic(L"\r\n[Zero IDE] ConPTY did not produce output. Check ZeroIDE.log.\r\n");
                ::KillTimer(edit_, kWatchdogTimer);
            }
        } else if (len == 0) {
            LogLine(L"terminal: %llu output bytes but EDIT text length=0", out);
            AppendDiagnostic(L"\r\n[Zero IDE] Output received but editor is empty. Check ZeroIDE.log.\r\n");
            ::KillTimer(edit_, kWatchdogTimer);
        } else {
            LogLine(L"terminal: output received, EDIT length=%d", len);
            ::KillTimer(edit_, kWatchdogTimer);
        }
        return 0;
    }
    if (msg == WM_TIMER && wParam == kEchoTimer) {
        if (edit_ != nullptr) {
            ::KillTimer(edit_, kEchoTimer);
            if (!pendingEcho_.empty() && outputBytes_.load() == echoOutputBytes_) {
                // ConPTY не вернул эхо — показываем накопленный ввод локально.
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    outputText_ += pendingEcho_;
                }
                RenderToEdit();
            }
            pendingEcho_.clear();
        }
        return 0;
    }
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        if (wParam == 'V' && (::GetKeyState(VK_CONTROL) & 0x8000)) {
            if (::OpenClipboard(hwnd)) {
                if (HANDLE data = ::GetClipboardData(CF_UNICODETEXT)) {
                    if (const auto* text = static_cast<const wchar_t*>(::GlobalLock(data))) {
                        std::wstring wide(text);
                        ::GlobalUnlock(data);
                        SendText(wide);
                    }
                }
                ::CloseClipboard();
            }
            return 0;
        }
        switch (wParam) {
        case VK_LEFT:   pty_.Write("\x1b[D"); break;
        case VK_RIGHT:  pty_.Write("\x1b[C"); break;
        case VK_UP:     pty_.Write("\x1b[A"); break;
        case VK_DOWN:   pty_.Write("\x1b[B"); break;
        case VK_HOME:   pty_.Write("\x1b[H"); break;
        case VK_END:    pty_.Write("\x1b[F"); break;
        case VK_PRIOR:  pty_.Write("\x1b[5~"); break;
        case VK_NEXT:   pty_.Write("\x1b[6~"); break;
        case VK_INSERT: pty_.Write("\x1b[2~"); break;
        case VK_DELETE: pty_.Write("\x1b[3~"); break;
        case VK_ESCAPE: pty_.Write("\x1b"); break;
        default: break;
        }
        return 0;
    }
    if (msg == WM_CHAR) {
        std::string s = EncodeChar(wParam);
        if (!s.empty()) {
            pty_.Write(s);
            // Локальный эхо только если ConPTY не вернул эхо (см. kEchoTimer).
            // Накапливаем символы, чтобы быстрый ввод не терял эхо.
            if (pendingEcho_.empty()) {
                echoOutputBytes_ = outputBytes_.load();
            }
            pendingEcho_.push_back(static_cast<wchar_t>(wParam));
            if (edit_ != nullptr) {
                ::SetTimer(edit_, kEchoTimer, kEchoMs, nullptr);
            }
        }
        return 0;
    }
    if (msg == WM_SIZE) {
        const LRESULT result = ::DefWindowProcW(hwnd, msg, wParam, lParam);
        ResizeTerminal();
        return result;
    }
    if (msg == WM_NCDESTROY) {
        ::RemoveWindowSubclass(hwnd, &TerminalView::SubclassProc, 1);
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

std::string TerminalView::EncodeChar(WPARAM ch)
{
    return Utf8FromWchar(ch);
}

void TerminalView::SetVisible(bool visible)
{
    visible_ = visible;
    if (edit_ == nullptr) return;
    ::ShowWindow(edit_, visible ? SW_SHOW : SW_HIDE);
    if (visible) {
        if (!watchdogStarted_) {
            watchdogStarted_ = true;
            watchdogAttempts_ = 0;
            ::SetTimer(edit_, kWatchdogTimer, kWatchdogMs, nullptr);
        }
        Focus();
    }
}

void TerminalView::ResizeTerminal()
{
    if (edit_ == nullptr) return;
    RECT ec = {};
    ::GetClientRect(edit_, &ec);
    if (ec.right <= 0 || ec.bottom <= 0) return;
    HFONT f = reinterpret_cast<HFONT>(::SendMessageW(edit_, WM_GETFONT, 0, 0));
    HDC dc = ::GetDC(edit_);
    if (dc != nullptr) {
        if (f != nullptr) ::SelectObject(dc, f);
        SIZE sz = {};
        TEXTMETRICW tm = {};
        ::GetTextExtentPoint32W(dc, L"M", 1, &sz);
        ::GetTextMetricsW(dc, &tm);
        int cols = ec.right / (sz.cx > 0 ? sz.cx : 8);
        int rows = ec.bottom / (tm.tmHeight > 0 ? tm.tmHeight : 16);
        if (cols < 1) cols = 1;
        if (rows < 1) rows = 1;
        cols_ = cols;
        rows_ = rows;
        ::ReleaseDC(edit_, dc);
        static int logged = 0;
        if (logged < 10) {
            ++logged;
            LogLine(L"terminal: resize %dx%d (client %ldx%ld)", cols, rows,
                    static_cast<long>(ec.right), static_cast<long>(ec.bottom));
        }
        pty_.Resize(cols, rows);
        RenderToEdit();
    }
}

} // namespace Giga::Terminal