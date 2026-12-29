// terminal_view.cpp — реализация встроенного терминала (EDIT + ConPTY).
#include "terminal_view.h"

#include "core/log.h"

using Giga::Diag::LogLine;

#include <commctrl.h>

#include <string>
#include <vector>

namespace Giga::Terminal {

namespace {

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

} // namespace

TerminalView::TerminalView(HWND parent, HINSTANCE inst)
    : parent_(parent), inst_(inst)
{
}

TerminalView::~TerminalView()
{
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
    } else {
        LogLine(L"terminal: CreateFontW(JetBrains Mono) failed");
    }

    // Подкласс: перехватываем ввод и отправляем в псевдоконсоль.
    ::SetWindowSubclass(edit_, &TerminalView::SubclassProc, 1, 0);

    const std::wstring exe = L"powershell.exe";
    const std::wstring cmdLine = L"powershell.exe -NoLogo";
    bool ok = pty_.Start(exe, cmdLine, L"", [this](const char* data, std::size_t size) {
        AppendOutput(data, size);
    });
    if (ok && edit_ != nullptr) {
        ResizeTerminal();
    } else {
        LogLine(L"terminal: pty start failed");
    }
    return ok;
}

void TerminalView::AppendOutput(const char* data, std::size_t size)
{
    static int logged = 0;
    if (logged < 50) {
        ++logged;
        LogLine(L"terminal: append %lu bytes", static_cast<unsigned long>(size));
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
    std::string chunk;
    {
        std::lock_guard<std::mutex> lock(mu_);
        chunk.swap(pending_);
    }
    if (chunk.empty() || edit_ == nullptr) return;

    // EDIT — Unicode-контроль, поэтому UTF-8 конвертируем в UTF-16.
    const int wlen = ::MultiByteToWideChar(CP_UTF8, 0, chunk.data(),
                                          static_cast<int>(chunk.size()), nullptr, 0);
    if (wlen <= 0) return;
    std::wstring wide(static_cast<std::size_t>(wlen), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, chunk.data(), static_cast<int>(chunk.size()),
                          wide.data(), wlen);

    // Дописываем в конец EDIT и прокручиваем к новому каретке.
    LRESULT len = ::SendMessageW(edit_, WM_GETTEXTLENGTH, 0, 0);
    ::SendMessageW(edit_, EM_SETSEL, len, len);
    ::SendMessageW(edit_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(wide.c_str()));
    ::SendMessageW(edit_, EM_SCROLLCARET, 0, 0);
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
    // Перенаправляем ввод в псевдоконсоль.
    // Клавиши, не генерирующие WM_CHAR (стрелки, Home/End, PgUp/PgDn,
    // Insert/Delete, Esc), обрабатываем здесь. Enter/Backspace/Tab/буквы
    // (включая Ctrl+букву, например Ctrl+C) приходят как WM_CHAR — они
    // форвардятся ниже, чтобы не отправлять управляющие символы дважды.
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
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
    if (edit_ != nullptr) {
        ::ShowWindow(edit_, visible ? SW_SHOW : SW_HIDE);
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
