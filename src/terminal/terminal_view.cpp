// terminal_view.cpp — реализация встроенного терминала (EDIT + ConPTY).
#include "terminal_view.h"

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
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | WS_TABSTOP,
        0, 0, 0, 0,
        parent_, nullptr, inst_, this);
    if (edit_ == nullptr) return false;

    font_ = ::CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    if (font_ != nullptr) {
        ::SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    }

    // Подкласс: перехватываем ввод и отправляем в псевдоконсоль.
    ::SetWindowSubclass(edit_, &TerminalView::SubclassProc, 1, 0);

    const std::wstring exe = L"powershell.exe";
    const std::wstring cmdLine = L"powershell.exe -NoLogo";
    bool ok = pty_.Start(exe, cmdLine, L"", [this](const char* data, std::size_t size) {
        AppendOutput(data, size);
    });
    return ok;
}

void TerminalView::AppendOutput(const char* data, std::size_t size)
{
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
    if (chunk.empty()) return;
    // Дописываем в конец EDIT.
    LRESULT len = ::SendMessageW(edit_, WM_GETTEXTLENGTH, 0, 0);
    ::SendMessageW(edit_, EM_SETSEL, len, len);
    ::SendMessageW(edit_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(chunk.c_str()));
    // Автопрокрутка вниз.
    ::SendMessageW(edit_, EM_LINESCROLL, 0, 100000);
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
    if (msg == WM_CHAR || msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        if (msg == WM_CHAR) {
            std::string s = EncodeChar(wParam);
            if (!s.empty()) pty_.Write(s);
        } else {
            switch (wParam) {
            case VK_RETURN: pty_.Write("\r"); break;
            case VK_BACK:   pty_.Write("\b"); break;
            case VK_TAB:    pty_.Write("\t"); break;
            case VK_ESCAPE: pty_.Write("\x1b"); break;
            case VK_LEFT:   pty_.Write("\x1b[D"); break;
            case VK_RIGHT:  pty_.Write("\x1b[C"); break;
            case VK_UP:     pty_.Write("\x1b[A"); break;
            case VK_DOWN:   pty_.Write("\x1b[B"); break;
            default: break; // прочие клавиши не форвардим (MVP)
            }
        }
        return 0; // не отдаём EDIT
    }
    if (msg == WM_SIZE) {
        ::MoveWindow(hwnd, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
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
        pty_.Resize(cols, rows);
    }
}

} // namespace Giga::Terminal
