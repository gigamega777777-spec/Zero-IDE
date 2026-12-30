// editor_view.cpp — реализация EditorView

#include "editor_view.h"

#include "core/log.h"
#include "core/fonts.h"
#include "filesystem/file_io.h"

using Giga::Diag::LogLine;

#include <ILexer.h>
#include <Lexilla.h>

#include <string>
#include <cstring>
#include <cwctype>
#include <filesystem>

namespace Giga::Editor {

namespace {

// Помощник: отправить сообщение Scintilla без возвращаемого значения.
inline void SciSend(HWND hwnd, UINT msg, WPARAM wParam = 0, LPARAM lParam = 0) noexcept
{
    ::SendMessageW(hwnd, msg, wParam, lParam);
}

// Помощник: получить текст из Scintilla (кодовая страница UTF-8).
std::string SciGetText(HWND hwnd)
{
    int length = static_cast<int>(::SendMessageW(hwnd, SCI_GETTEXTLENGTH, 0, 0));
    if (length <= 0) {
        return std::string();
    }

    std::string buffer;
    buffer.resize(static_cast<std::size_t>(length) + 1); // +1 для завершающего NUL
    ::SendMessageW(hwnd, SCI_GETTEXT, static_cast<WPARAM>(buffer.size()),
                   reinterpret_cast<LPARAM>(buffer.data()));
    buffer.resize(static_cast<std::size_t>(length));
    return buffer;
}

} // namespace

EditorView::EditorView(HWND parent, HINSTANCE instance, int controlId)
    : scintilla_(nullptr)
    , instance_(instance)
    , controlId_(controlId)
    , lineNumbersVisible_(true)
    , wordWrap_(false)
{
    // Создаём контрол Scintilla как дочернее окно.
    // Класс "Scintilla" должен быть зарегистрирован через Scintilla_RegisterClasses()
    // до создания любого контроллера (вызывается из Application::Initialize).
    scintilla_ = ::CreateWindowW(
        L"Scintilla",                // зарегистрированный класс Scintilla
        L"",                         // текст окна (не используется)
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | WS_CLIPSIBLINGS |
            ES_MULTILINE | WS_TABSTOP,
        0, 0, 0, 0,                  // размер задаётся родителем при WM_SIZE
        parent,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(controlId)),
        instance,
        nullptr);

    if (scintilla_ == nullptr) {
        return;
    }

    Configure();
}

EditorView::~EditorView()
{
    if (scintilla_ != nullptr) {
        ::DestroyWindow(scintilla_);
        scintilla_ = nullptr;
    }
}

void EditorView::Configure()
{
    if (scintilla_ == nullptr) {
        return;
    }

    // UTF-8 — родная кодировка Scintilla, совместима с нашим file_io.
    SciSend(scintilla_, SCI_SETCODEPAGE, SC_CP_UTF8, 0);

    // Табуляция: 4 пробела, использовать пробелы вместо табов.
    SciSend(scintilla_, SCI_SETTABWIDTH, 4, 0);
    SciSend(scintilla_, SCI_SETUSETABS, 0, 0);
    SciSend(scintilla_, SCI_SETINDENT, 4, 0);

    // Номера строк (margin 0).
    SetLineNumbersVisible(lineNumbersVisible_);

    // Подсветка текущей строки.
    SciSend(scintilla_, SCI_SETCARETLINEVISIBLE, 1, 0);
    SciSend(scintilla_, SCI_SETCARETLINEBACK, 0xFFF0E0, 0); // светло-оранжевый

    // Автозавершение скобок и кавычек не встроено в Scintilla по умолчанию;
    // будет реализовано на уровне Application (обработка WM_CHAR).

    // Шрифт по умолчанию: JetBrains Mono 10.
    SciSend(scintilla_, SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>(L"JetBrains Mono"));
    SciSend(scintilla_, SCI_STYLESETSIZE, STYLE_DEFAULT, 10);

    // Цвета по умолчанию.
    SciSend(scintilla_, SCI_STYLESETFORE, STYLE_DEFAULT, 0x000000); // чёрный текст
    SciSend(scintilla_, SCI_STYLESETBACK, STYLE_DEFAULT, 0xFFFFFF); // белый фон

    ApplyFont();
    LogLine(Diag::FontFamilyAvailable(L"JetBrains Mono")
                ? L"editor: JetBrains Mono 10 applied to all styles"
                : L"editor: JetBrains Mono unavailable, Scintilla fallback");
}

void EditorView::ApplyFont()
{
    if (scintilla_ == nullptr) {
        return;
    }
    // ВАЖНО: SCI_STYLESETFONT принимает const char* (не wchar_t*).
    // Широкая строка обрезалась бы до первого NUL, и шрифт не применялся бы.
    static const char kFontName[] = "JetBrains Mono";
    for (int style = 0; style < STYLE_MAX; ++style) {
        SciSend(scintilla_, SCI_STYLESETFONT, style, reinterpret_cast<LPARAM>(kFontName));
        SciSend(scintilla_, SCI_STYLESETSIZE, style, 10);
    }
}

void EditorView::SetLineNumbersVisible(bool visible)
{
    lineNumbersVisible_ = visible;
    if (scintilla_ == nullptr) {
        return;
    }
    int width = visible ? 40 : 0;
    SciSend(scintilla_, SCI_SETMARGINWIDTHN, 0, width);
    SciSend(scintilla_, SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
}

void EditorView::SetWordWrap(bool wrap)
{
    wordWrap_ = wrap;
    if (scintilla_ == nullptr) {
        return;
    }
    SciSend(scintilla_, SCI_SETWRAPMODE, wrap ? SC_WRAP_WORD : SC_WRAP_NONE, 0);
}

bool EditorView::IsLineNumbersVisible() const noexcept
{
    return lineNumbersVisible_;
}

bool EditorView::IsWordWrap() const noexcept
{
    return wordWrap_;
}

void EditorView::SetLexer(LexerType type)
{
    ApplyLexer(type);
}

void EditorView::DetectLexerFromPath()
{
    if (currentPath_.empty()) {
        SetLexer(LexerType::None);
        return;
    }
    SetLexer(DetectLexerByExtension(currentPath_));
}

void EditorView::ApplyLexer(LexerType type)
{
    if (scintilla_ == nullptr) {
        return;
    }

    const char* lexerName = nullptr;
    switch (type) {
    case LexerType::HTML:
        lexerName = "html";
        break;
    case LexerType::CSS:
        lexerName = "css";
        break;
    case LexerType::JavaScript:
        lexerName = "javascript";
        break;
    case LexerType::Python:
        lexerName = "python";
        break;
    case LexerType::None:
    default:
        lexerName = "null";
        break;
    }

    if (lexerName != nullptr) {
        ILexer5* lexer = CreateLexer(lexerName);
        if (lexer != nullptr) {
            SciSend(scintilla_, SCI_SETILEXER, reinterpret_cast<WPARAM>(lexer), 0);
            ApplyFont();
        }
    }
}

LexerType EditorView::DetectLexerByExtension(const std::filesystem::path& path)
{
    auto ext = path.extension();
    if (ext.empty()) {
        return LexerType::None;
    }

    // Приводим к нижнему регистру для сравнения.
    std::wstring extLower = ext.wstring();
    for (auto& ch : extLower) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }

    if (extLower == L".html" || extLower == L".htm") {
        return LexerType::HTML;
    }
    if (extLower == L".css") {
        return LexerType::CSS;
    }
    if (extLower == L".js" || extLower == L".jsx" ||
        extLower == L".ts" || extLower == L".tsx") {
        return LexerType::JavaScript;
    }
    if (extLower == L".py" || extLower == L".pyw") {
        return LexerType::Python;
    }

    return LexerType::None;
}

bool EditorView::OpenFile(const std::filesystem::path& path)
{
    if (!std::filesystem::exists(path)) {
        return false;
    }

    std::string text;
    std::error_code ec;
    if (!Giga::Filesystem::ReadText(path, text, ec)) {
        return false;
    }

    SetText(text);
    currentPath_ = path;
    DetectLexerFromPath();
    MarkSaved();

    return true;
}

bool EditorView::SaveFile()
{
    if (currentPath_.empty()) {
        return false;
    }
    return SaveFileAs(currentPath_);
}

bool EditorView::SaveFileAs(const std::filesystem::path& path)
{
    if (scintilla_ == nullptr) {
        return false;
    }

    std::string text = GetText();

    std::error_code ec;
    if (!Giga::Filesystem::WriteText(path, text, ec)) {
        return false;
    }

    currentPath_ = path;
    DetectLexerFromPath();
    MarkSaved();

    return true;
}

std::string EditorView::GetText() const
{
    return SciGetText(scintilla_);
}

void EditorView::SetText(const std::string& text)
{
    if (scintilla_ == nullptr) {
        return;
    }
    SciSend(scintilla_, SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
    SciSend(scintilla_, SCI_SETSAVEPOINT, 0, 0); // помечаем как не изменённый
}

bool EditorView::IsModified() const
{
    if (scintilla_ == nullptr) {
        return false;
    }
    return ::SendMessageW(scintilla_, SCI_GETMODIFY, 0, 0) != 0;
}

void EditorView::MarkSaved()
{
    if (scintilla_ == nullptr) {
        return;
    }
    SciSend(scintilla_, SCI_SETSAVEPOINT, 0, 0);
}

} // namespace Giga::Editor
