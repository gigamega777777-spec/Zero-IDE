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

VtScreen::VtScreen()
    : cells_(static_cast<std::size_t>(kMaxCols) * kMaxRows, L' ')
{
}

int VtScreen::Arg(const std::vector<int>& params, int index, int defaultValue)
{
    if (index < 0 || index >= static_cast<int>(params.size())) {
        return defaultValue;
    }
    return params[index];
}

int VtScreen::Clamp(int value, int low, int high)
{
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

void VtScreen::SetSize(int cols, int rows)
{
    if (cols < 1) cols = 1;
    if (cols > kMaxCols) cols = kMaxCols;
    if (rows < 1) rows = 1;
    if (rows > kMaxRows) rows = kMaxRows;
    if (cols == cols_ && rows == rows_) return;

    const int oldCols = cols_;
    const int oldRows = rows_;
    std::vector<wchar_t> old;
    old.swap(cells_);

    cells_.assign(static_cast<std::size_t>(kMaxCols) * kMaxRows, L' ');
    cols_ = cols;
    rows_ = rows;

    const int copyCols = std::min(oldCols, cols_);
    const int copyRows = std::min(oldRows, rows_);
    for (int r = 0; r < copyRows; ++r) {
        std::copy_n(old.begin() + static_cast<std::size_t>(r) * oldCols,
                    copyCols, cells_.begin() + static_cast<std::size_t>(r) * cols_);
    }
    curRow_ = Clamp(curRow_, 0, rows_ - 1);
    curCol_ = Clamp(curCol_, 0, cols_ - 1);
}

void VtScreen::ScrollUp()
{
    if (rows_ <= 1) return;
    std::memmove(cells_.data(),
                cells_.data() + cols_,
                sizeof(wchar_t) * static_cast<std::size_t>(rows_ - 1) * cols_);
    std::fill(cells_.end() - cols_, cells_.end(), L' ');
}

void VtScreen::Newline()
{
    if (curRow_ == rows_ - 1) {
        ScrollUp();
    } else {
        ++curRow_;
    }
    curCol_ = 0;
}

void VtScreen::Put(wchar_t ch)
{
    if (ch == L'\r') {
        curCol_ = 0;
        return;
    }
    if (ch == L'\n') {
        Newline();
        return;
    }
    if (ch == L'\b') {
        if (curCol_ > 0) {
            --curCol_;
            cells_[static_cast<std::size_t>(curRow_) * cols_ + curCol_] = L' ';
        }
        return;
    }
    if (ch == L'\t') {
        const int next = (curCol_ / 8 + 1) * 8;
        const std::size_t rowStart = static_cast<std::size_t>(curRow_) * cols_;
        if (next >= cols_) {
            std::fill(cells_.begin() + rowStart + curCol_,
                      cells_.begin() + rowStart + cols_, L' ');
            curCol_ = 0;
            Newline();
        } else {
            std::fill(cells_.begin() + rowStart + curCol_,
                      cells_.begin() + rowStart + next, L' ');
            curCol_ = next;
        }
        return;
    }
    if (ch == 0 || ch < 0x20 || ch == 0x7F) {
        return; // прочие управляющие символы не печатаем
    }

    if (curCol_ >= cols_) {
        curCol_ = 0;
        Newline();
    }
    cells_[static_cast<std::size_t>(curRow_) * cols_ + curCol_] = ch;
    ++curCol_;
    if (curCol_ >= cols_) {
        if (curRow_ == rows_ - 1) {
            ScrollUp();
        } else {
            ++curRow_;
        }
        curCol_ = 0;
    }
}

void VtScreen::EraseDisplay(int mode)
{
    if (mode == 2) {
        std::fill(cells_.begin(), cells_.end(), L' ');
        return;
    }
    const std::size_t cursorPos = static_cast<std::size_t>(curRow_) * cols_ + curCol_;
    if (mode == 1) {
        std::fill(cells_.begin(), cells_.begin() + static_cast<std::ptrdiff_t>(cursorPos), L' ');
    } else {
        std::fill(cells_.begin() + static_cast<std::ptrdiff_t>(cursorPos), cells_.end(), L' ');
    }
}

void VtScreen::EraseLine(int mode)
{
    const std::size_t rowStart = static_cast<std::size_t>(curRow_) * cols_;
    if (mode == 2) {
        std::fill(cells_.begin() + rowStart, cells_.begin() + rowStart + cols_, L' ');
        return;
    }
    if (mode == 1) {
        std::fill(cells_.begin() + rowStart,
                  cells_.begin() + rowStart + curCol_ + 1, L' ');
        return;
    }
    std::fill(cells_.begin() + rowStart + curCol_, cells_.begin() + rowStart + cols_, L' ');
}

void VtScreen::ApplyCsi(bool privateMode, const std::vector<int>& params, wchar_t final)
{
    if (privateMode) {
        // Приватные режимы (?, 25l/h и т.п.) для отрисовки не важны.
        return;
    }

    switch (final) {
    case L'A':
        curRow_ = Clamp(curRow_ - Arg(params, 0, 1), 0, rows_ - 1);
        break;
    case L'B':
        curRow_ = Clamp(curRow_ + Arg(params, 0, 1), 0, rows_ - 1);
        break;
    case L'C':
        curCol_ = Clamp(curCol_ + Arg(params, 0, 1), 0, cols_ - 1);
        break;
    case L'D':
        curCol_ = Clamp(curCol_ - Arg(params, 0, 1), 0, cols_ - 1);
        break;
    case L'E':
        curRow_ = Clamp(curRow_ + Arg(params, 0, 1), 0, rows_ - 1);
        curCol_ = 0;
        break;
    case L'F':
        curRow_ = Clamp(curRow_ - Arg(params, 0, 1), 0, rows_ - 1);
        curCol_ = 0;
        break;
    case L'G':
        curCol_ = Clamp(Arg(params, 0, 1) - 1, 0, cols_ - 1);
        break;
    case L'd':
        curRow_ = Clamp(Arg(params, 0, 1) - 1, 0, rows_ - 1);
        break;
    case L'H':
    case L'f':
        curRow_ = Clamp(Arg(params, 0, 1) - 1, 0, rows_ - 1);
        curCol_ = Clamp(Arg(params, 1, 1) - 1, 0, cols_ - 1);
        break;
    case L'J':
        EraseDisplay(Arg(params, 0, 0));
        break;
    case L'K':
        EraseLine(Arg(params, 0, 0));
        break;
    case L'm':
        // SGR: цвета/курсив не эмулируются, но последовательность пропускаем.
        break;
    case L's':
    case L'u':
        // Сохранение/восстановление курсора не нужно для простого экрана.
        break;
    default:
        break;
    }
}

void VtScreen::HandleCsi(const std::wstring& text, std::size_t& i)
{
    i += 2; // ESC [
    bool privateMode = false;
    if (i < text.size() && text[i] == L'?') {
        privateMode = true;
        ++i;
    }

    std::vector<int> params;
    int value = 0;
    bool hasValue = false;
    while (i < text.size()) {
        const wchar_t c = text[i];
        if (c >= L'0' && c <= L'9') {
            value = value * 10 + (c - L'0');
            hasValue = true;
            ++i;
        } else if (c == L';') {
            params.push_back(hasValue ? value : 0);
            value = 0;
            hasValue = false;
            ++i;
        } else if (c >= 0x40 && c <= 0x7E) {
            params.push_back(hasValue ? value : 0);
            ApplyCsi(privateMode, params, c);
            ++i;
            return;
        } else {
            ++i; // интермедиаты и прочий мусор CSI
        }
    }
}

void VtScreen::HandleEscape(const std::wstring& text, std::size_t& i)
{
    if (i + 1 >= text.size()) {
        i = text.size();
        return;
    }
    const wchar_t next = text[i + 1];
    if (next == L'[') {
        HandleCsi(text, i);
        return;
    }
    if (next == L']') {
        // OSC: заголовок окна, clipboard и т.п. для отрисовки не нужны.
        i += 2;
        while (i < text.size()) {
            if (text[i] == L'\a') {
                ++i;
                break;
            }
            if (text[i] == 0x1B && i + 1 < text.size() && text[i + 1] == L'\\') {
                i += 2;
                break;
            }
            ++i;
        }
        return;
    }
    i += 2; // простая ESC-последовательность
}

void VtScreen::Feed(const std::wstring& text)
{
    std::size_t i = 0;
    while (i < text.size()) {
        wchar_t ch = text[i];
        if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < text.size() &&
            text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) {
            // Суррогатная пара: сохраняем обе половины, чтобы строка осталась
            // валидной UTF-16 (REPLACESEL/EDIT ожидают wchar_t).
            Put(ch);
            Put(text[i + 1]);
            i += 2;
            continue;
        }
        if (ch == 0x1B) {
            HandleEscape(text, i);
            continue;
        }
        Put(ch);
        ++i;
    }
}

void VtScreen::Render(std::wstring& out) const
{
    out.clear();
    out.reserve(static_cast<std::size_t>(rows_) * (static_cast<std::size_t>(cols_) + 2));
    for (int r = 0; r < rows_; ++r) {
        const wchar_t* row = cells_.data() + static_cast<std::size_t>(r) * cols_;
        std::size_t end = static_cast<std::size_t>(cols_);
        while (end > 0 && row[end - 1] == L' ') {
            --end;
        }
        out.append(row, end);
        if (r + 1 < rows_) {
            out += L"\r\n";
        }
    }
}

void VtScreen::RenderTail(std::wstring& out, std::size_t maxChars) const
{
    std::wstring full;
    Render(full);
    if (full.size() <= maxChars) {
        out = full;
        return;
    }
    out = full.substr(full.size() - maxChars);
}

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
    screen_.Feed(text);
    RenderToEdit();
}

int TerminalView::TextLength() const
{
    if (edit_ == nullptr) {
        return 0;
    }
    return static_cast<int>(::SendMessageW(edit_, WM_GETTEXTLENGTH, 0, 0));
}

bool TerminalView::ScreenContains(const wchar_t* needle) const
{
    if (needle == nullptr) {
        return false;
    }
    std::wstring text;
    screen_.Render(text);
    return text.find(needle) != std::wstring::npos;
}

void TerminalView::ScreenTail(std::wstring& out, std::size_t maxChars) const
{
    screen_.RenderTail(out, maxChars);
}

bool TerminalView::IsFocused() const
{
    return edit_ != nullptr && ::GetFocus() == edit_;
}

bool TerminalView::Focus()
{
    if (edit_ == nullptr || !::IsWindow(edit_) || !::IsWindowVisible(edit_)) {
        return false;
    }
    // Поднимаем терминал над соседними панелями: MoveWindow/ресайз
    // не меняют z-order, и старый фон/редактор не должен перекрывать клики.
    ::SetWindowPos(edit_, HWND_TOP, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (::GetFocus() != edit_) {
        ::SetForegroundWindow(parent_);
        ::SetFocus(edit_);
    }
    return ::GetFocus() == edit_;
}

void TerminalView::RenderToEdit()
{
    if (edit_ == nullptr) {
        return;
    }
    std::wstring text;
    screen_.Render(text);
    if (text.empty()) {
        return;
    }
    // EDIT — Unicode-контроль; screen_ уже в UTF-16. Полная замена текста
    // держит курсор в конце и не оставляет ANSI-escape-мусора на экране.
    // SetWindowTextW надёжнее EM_REPLACESEL: последний может не сработать,
    // если выделение выходит за текущие границы текста (проверено в CI-логе:
    // repl=0, после того как SetWindowTextW устанавливал текст без проблем).
    std::wstring editText = text;
    for (std::size_t i = 0; i < editText.size();) {
        const wchar_t c = editText[i];
        if (c >= 0xD800 && c <= 0xDBFF) {
            if (i + 1 < editText.size() && editText[i + 1] >= 0xDC00 &&
                editText[i + 1] <= 0xDFFF) {
                i += 2;
                continue;
            }
            editText[i] = L'\uFFFD';
            ++i;
        } else if (c >= 0xDC00 && c <= 0xDFFF) {
            editText[i] = L'\uFFFD';
            ++i;
        } else {
            ++i;
        }
    }

    ::SetWindowTextW(edit_, editText.c_str());
    ::SendMessageW(edit_, EM_SETSEL, static_cast<WPARAM>(editText.size()),
                  static_cast<LPARAM>(editText.size()));
    int after = TextLength();
    if (after != static_cast<int>(editText.size())) {
        // Резервный путь: замена через явное выделение 0..N.
        ::SendMessageW(edit_, EM_SETSEL, 0, static_cast<LPARAM>(editText.size()));
        ::SendMessageW(edit_, EM_REPLACESEL, FALSE,
                      reinterpret_cast<LPARAM>(editText.c_str()));
        after = TextLength();
    }
    static int logged = 0;
    if (after != static_cast<int>(editText.size()) && logged < 20) {
        ++logged;
        LogLine(L"terminal: render FAILED chars=%llu after=%d style=0x%08lx",
                static_cast<unsigned long long>(editText.size()), after,
                ::GetWindowLongPtrW(edit_, GWL_STYLE));
    }
    ::SendMessageW(edit_, EM_SCROLLCARET, 0, 0);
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

    // Показываем только отрисованный экран: последовательности ANSI
    // (очистка экрана, курсор, SGR) не должны попадать в EDIT.
    screen_.SetSize(cols_ > 0 ? cols_ : 120, rows_ > 0 ? rows_ : 30);
    screen_.Feed(wide);
    RenderToEdit();

    {
        std::lock_guard<std::mutex> lock(transcriptMu_);
        transcript_ += wide;
        if (transcript_.size() > 4u * 1024u * 1024u) {
            transcript_.erase(0, 1024u * 1024u);
        }
    }

    static int logged = 0;
    if (logged < 20) {
        ++logged;
        LogLine(L"terminal: edit len=%d visible=%d",
                TextLength(), ::IsWindowVisible(edit_) ? 1 : 0);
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
    // Клик/двойной клик по терминалу явно приводит фокус к EDIT: это
    // защищает от случаев, когда родитель или другой ребёнок забирает
    // фокус после ShowWindow/MoveWindow.
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        ::SetFocus(hwnd);
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_TIMER && wParam == kEchoTimer) {
        if (edit_ != nullptr) {
            ::KillTimer(edit_, kEchoTimer);
            if (!pendingEcho_.empty() && outputBytes_.load() == echoOutputBytes_) {
                // ConPTY не вернул эхо за kEchoMs — рисуем ввод локально
                // в текущей позиции курсора VT-экрана.
                LogLine(L"terminal: local echo fallback (%u ms, no pty output)", kEchoMs);
                screen_.Echo(pendingEcho_);
                RenderToEdit();
            }
            pendingEcho_.clear();
        }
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
        if (!s.empty()) {
            pty_.Write(s);
            // Накапливаем ввод: если ConPTY не пришлёт эхо за kEchoMs,
            // отрисуем его локально (например, старые консоли/профили).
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
        // Сначала даём EDIT обработать размер, потом пересчитываем
        // псевдоконсоль и экран (без реентрантных сообщений внутри WM_SIZE).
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
    if (edit_ == nullptr) {
        return;
    }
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
        if (cols < 1) cols = 1;
        if (rows < 1) rows = 1;
        cols_ = cols;
        rows_ = rows;
        screen_.SetSize(cols, rows);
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
