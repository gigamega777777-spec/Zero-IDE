// terminal_view.cpp — реализация встроенного терминала (EDIT + ConPTY).
#include "terminal_view.h"

#include "core/log.h"
#include "core/fonts.h"

using Giga::Diag::LogLine;

#include <commctrl.h>

#include <string>
#include <vector>

namespace Giga::Terminal {

namespace {

std::wstring ResolvePowerShellExe()
{
    // Ищем полный путь: CreateProcessW с относительным именем и псевдоконсолью
    // в некоторых окружениях возвращает ERROR_FILE_NOT_FOUND (2), хотя файл
    // доступен через PATH/системный каталог.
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

// Убирает ANSI/VT-последовательности (CSI/OSC/прочие ESC), чтобы
// сравнивать строки транскрипта с маркером без escape-мусора.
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
            // OSC: до BEL или ST (ESC \)
            i += 2;
            while (i < text.size()) {
                if (text[i] == L'\a') {
                    ++i;
                    break;
                }
                if (text[i] == L'\033' && i + 1 < text.size() && text[i + 1] == L'\\') {
                    i += 2;
                    break;
                }
                ++i;
            }
            continue;
        }
        if (text[i + 1] == L'[') {
            // CSI: параметры/интермедиаты до финального байта 0x40–0x7E
            i += 2;
            while (i < text.size()) {
                const wchar_t c = text[i];
                if (c >= 0x40 && c <= 0x7E) {
                    ++i;
                    break;
                }
                ++i;
            }
            continue;
        }
        ++i; // прочая ESC-последовательность: пропускаем ESC и следующий байт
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

    // Сначала останавливаем сессию и поток чтения: иначе reader может
    // обращаться к pending_/mu_ после их уничтожения (порядок членов).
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
            ES_MULTILINE | ES_AUTOVSCROLL | WS_TABSTOP,
        0, 0, 0, 0,
        parent_, nullptr, inst_, this);
    if (edit_ == nullptr) {
        LogLine(L"terminal: EDIT creation failed");
        return false;
    }

    // Сеттим userdata сразу после создания: подкласс вешается позже, и
    // WM_NCCREATE (который обычно задаёт this) уже не придёт.
    ::SetWindowLongPtrW(edit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    // Контрол создаётся скрытым: видимость управляется SetVisible/Layout,
    // иначе он появляется 0×0 в случайном месте при старте.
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

    // Подкласс: перехватываем ввод и отправляем в псевдоконсоль.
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

void TerminalView::AppendText(const std::wstring& text)
{
    if (edit_ == nullptr || text.empty()) {
        return;
    }
    const LRESULT len = ::SendMessageW(edit_, WM_GETTEXTLENGTH, 0, 0);
    ::SendMessageW(edit_, EM_SETSEL, len, len);
    ::SendMessageW(edit_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
    ::SendMessageW(edit_, EM_SCROLLCARET, 0, 0);

    {
        std::lock_guard<std::mutex> lock(transcriptMu_);
        transcript_ += text;
        if (transcript_.size() > 4u * 1024u * 1024u) {
            transcript_.erase(0, 1024u * 1024u);
        }
    }
}

bool TerminalView::Contains(const wchar_t* needle) const
{
    if (needle == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(transcriptMu_);
    return transcript_.find(needle) != std::wstring::npos;
}

bool TerminalView::ContainsLine(const wchar_t* line) const
{
    if (line == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(transcriptMu_);

    // В транскрипте есть VT-последовательности (курсор, очистка экрана).
    // Срезаем их, иначе строка вывода не совпадёт с маркером целиком.
    std::wstring clean = StripAnsiSequences(transcript_);
    std::size_t pos = 0;
    while (pos <= clean.size()) {
        std::size_t end = clean.find(L'\n', pos);
        std::wstring current = clean.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos);
        if (!current.empty() && current.back() == L'\r') {
            current.pop_back();
        }
        if (current == line) {
            return true;
        }
        if (end == std::wstring::npos) {
            break;
        }
        pos = end + 1;
    }
    return false;
}

// Selftest/диагностика передают широкую строку; конвертируем в UTF-8
// (именно этот код pty и ждёт).
bool TerminalView::ContainsSanitized(const wchar_t* needle) const
{
    if (needle == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(transcriptMu_);
    return StripAnsiSequences(transcript_).find(needle) != std::wstring::npos;
}

void TerminalView::TerminalTailSanitized(wchar_t* buf, int cch) const
{
    if (buf == nullptr || cch <= 0) {
        return;
    }
    buf[0] = L'\0';
    std::lock_guard<std::mutex> lock(transcriptMu_);
    std::wstring clean = StripAnsiSequences(transcript_);
    if (clean.size() > static_cast<std::size_t>(cch - 1)) {
        clean.erase(0, clean.size() - static_cast<std::size_t>(cch - 1));
    }
    for (std::size_t i = 0; i < clean.size(); ++i) {
        buf[i] = clean[i];
    }
    buf[clean.size()] = L'\0';
}

bool TerminalView::SendText(const std::wstring& text)
{
    if (edit_ == nullptr || !pty_.IsRunning()) {
        return false;
    }
    const int n = ::WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) {
        return false;
    }
    std::string utf8(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), n, nullptr, nullptr);
    pty_.Write(utf8);
    return true;
}

void TerminalView::AppendDiagnostic(const wchar_t* text)
{
    LogLine(L"terminal: diagnostic: %s", text);
    AppendText(text);
}

void TerminalView::AppendOutput(const char* data, std::size_t size)
{
    static int logged = 0;
    outputBytes_.fetch_add(static_cast<unsigned long long>(size),
                                     std::memory_order_relaxed);
    if (logged < 50) {
        ++logged;
        LogLine(L"terminal: append %lu bytes total=%llu", static_cast<unsigned long>(size),
                outputBytes_.load());
    }
    { // Потокобезопасное накопление в буфер.
        std::lock_guard<std::mutex> lock(mu_);
        pending_.append(data, size);
    }
    if (edit_ != nullptr) {
        ::PostMessageW(edit_, WM_TERM_DATA, 0, 0);
    }
}

void TerminalView::DrainOutput()
{
    // Конвертируем только полные последовательности UTF-8; неполный хвост
    // (pipe мог разрезать кодюинт) остаётся в pending_ до следующего куска.
    std::string complete;
    {
        std::lock_guard<std::mutex> lock(mu_);
        std::size_t completeLen = 0;
        while (completeLen < pending_.size()) {
            const unsigned char c = static_cast<unsigned char>(pending_[completeLen]);
            if (c < 0x80) {
                ++completeLen;
                continue;
            }
            int extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : -1;
            if (extra < 0) {
                // Одиночный continuation-байт в неверной позиции: выбрасываем.
                pending_.erase(completeLen, 1);
                continue;
            }
            if (completeLen + extra >= pending_.size()) {
                break; // ждём остаток кодюинта
            }
            bool valid = true;
            for (int i = 1; i <= extra; ++i) {
                if ((static_cast<unsigned char>(pending_[completeLen + i]) & 0xC0) != 0x80) {
                    valid = false;
                    break;
                }
            }
            if (!valid) {
                pending_.erase(completeLen, 1);
                continue;
            }
            completeLen += extra + 1;
        }
        complete.assign(pending_.begin(), pending_.begin() + completeLen);
        pending_.erase(0, completeLen);
    }
    if (complete.empty() || edit_ == nullptr) return;

    // EDIT — Unicode-контроль, поэтому UTF-8 конвертируем в UTF-16.
    const int wlen = ::MultiByteToWideChar(CP_UTF8, 0, complete.data(),
                                          static_cast<int>(complete.size()), nullptr, 0);
    if (wlen <= 0) return;
    std::wstring wide(static_cast<std::size_t>(wlen), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, complete.data(), static_cast<int>(complete.size()),
                          wide.data(), wlen);

    // Дописываем в конец EDIT и прокручиваем к новому каретке.
    AppendText(wide);

    static int logged = 0;
    if (logged < 20) {
        ++logged;
        const int len = static_cast<int>(::SendMessageW(edit_, WM_GETTEXTLENGTH, 0, 0));
        LogLine(L"terminal: edit len=%d visible=%d", len,
                ::IsWindowVisible(edit_) ? 1 : 0);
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
    if (msg == WM_TIMER && wParam == kWatchdogTimer) {
        if (edit_ == nullptr) {
            return 0;
        }
        const unsigned long long out = outputBytes_.load();
        const int len = static_cast<int>(::SendMessageW(edit_, WM_GETTEXTLENGTH, 0, 0));
        if (out == 0) {
            if (watchdogAttempts_ < 1) {
                ++watchdogAttempts_;
                LogLine(L"terminal: no output after %u ms, restarting pty (attempt %d)",
                        kWatchdogMs, watchdogAttempts_);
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
    // Перенаправляем ввод в псевдоконсоль.
    // Клавиши, не генерирующие WM_CHAR (стрелки, Home/End, PgUp/PgDn,
    // Insert/Delete, Esc), обрабатываем здесь. Enter/Backspace/Tab/буквы
    // (включая Ctrl+букву, например Ctrl+C) приходят как WM_CHAR — они
    // форвардятся ниже, чтобы не отправлять управляющие символы дважды.
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        if (wParam == 'V' && (::GetKeyState(VK_CONTROL) & 0x8000)) {
            if (::OpenClipboard(hwnd)) {
                if (HANDLE data = ::GetClipboardData(CF_UNICODETEXT)) {
                    if (const auto* text = static_cast<const wchar_t*>(::GlobalLock(data))) {
                        std::wstring wide(text);
                        ::GlobalUnlock(data);
                        const int n = ::WideCharToMultiByte(
                            CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                            nullptr, 0, nullptr, nullptr);
                        if (n > 0) {
                            std::string utf8(static_cast<std::size_t>(n), '\0');
                            ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(),
                                                  static_cast<int>(wide.size()), utf8.data(), n,
                                                  nullptr, nullptr);
                            pty_.Write(utf8);
                        }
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
        if (!s.empty()) pty_.Write(s);
        return 0;
    }
    if (msg == WM_SIZE) {
        // Размер контрола уже задан родителем (Layout/MoveWindow);
        // пересчитываем только размер псевдоконсоли.
        ResizeTerminal();
        return 0;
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
    if (edit_ == nullptr) {
        return;
    }
    ::ShowWindow(edit_, visible ? SW_SHOW : SW_HIDE);
    if (visible && !watchdogStarted_) {
        watchdogStarted_ = true;
        watchdogAttempts_ = 0;
        ::SetTimer(edit_, kWatchdogTimer, kWatchdogMs, nullptr);
    }
}

void TerminalView::ResizeTerminal()
{
    if (edit_ == nullptr) return;
    RECT ec = {};
    ::GetClientRect(edit_, &ec);
    if (ec.right <= 0 || ec.bottom <= 0) return; // контрол ещё не размещён (0×0)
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
        ::ReleaseDC(edit_, dc);
        static int logged = 0;
        if (logged < 10) {
            ++logged;
            LogLine(L"terminal: resize %dx%d (client %ldx%ld)", cols, rows,
                    static_cast<long>(ec.right), static_cast<long>(ec.bottom));
        }
        pty_.Resize(cols, rows);
    }
}

} // namespace Giga::Terminal
