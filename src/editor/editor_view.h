// editor_view.h — обёртка над одним контроллером Scintilla.
// Каждая вкладка редактора = один ExсEditorView.

#pragma once

#include <windows.h>
#include <Scintilla.h>
#include <string>
#include <filesystem>

namespace Giga::Editor {

enum class LexerType {
    None,
    HTML,
    CSS,
    JavaScript,
    Python
};

class EditorView {
public:
    EditorView(HWND parent, HINSTANCE instance, int controlId);
    ~EditorView();

    EditorView(const EditorView&) = delete;
    EditorView& operator=(const EditorView&) = delete;

    HWND Handle() const noexcept { return scintilla_; }
    int ControlId() const noexcept { return controlId_; }

    const std::filesystem::path& CurrentPath() const noexcept { return currentPath_; }
    void SetCurrentPath(const std::filesystem::path& path) noexcept { currentPath_ = path; }

    // Открыть файл в редакторе. Возвращает true при успехе.
    bool OpenFile(const std::filesystem::path& path);

    // Сохранить файл по текущему пути. Если пути нет — возвращает false.
    bool SaveFile();

    // Сохранить файл по указанному пути.
    bool SaveFileAs(const std::filesystem::path& path);

    // Установить лексическую подсветку вручную.
    void SetLexer(LexerType type);

    // Автоопределить лексическую подсветку по расширению файла.
    void DetectLexerFromPath();

    // Признак несохранённых изменений.
    bool IsModified() const;

    // Отметить документ как сохранённый.
    void MarkSaved();

    // Настроить редактор (отступы, перенос строк, номера строк и т.д.).
    void Configure();

    // Включить/выключить отображение номеров строк.
    void SetLineNumbersVisible(bool visible);
    bool IsLineNumbersVisible() const noexcept;

    // Включить/выключить перенос по словам.
    void SetWordWrap(bool wrap);
    bool IsWordWrap() const noexcept;

    // Получить текст редактора (UTF-8).
    std::string GetText() const;

    // Установить текст редактора (UTF-8).
    void SetText(const std::string& text);

private:
    HWND scintilla_;
    HINSTANCE instance_;
    int controlId_;
    std::filesystem::path currentPath_;
    bool lineNumbersVisible_;
    bool wordWrap_;

    void ApplyLexer(LexerType type);
    void ApplyFont();
    static LexerType DetectLexerByExtension(const std::filesystem::path& path);
};

} // namespace Giga::Editor
