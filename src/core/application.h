// application.h — основной класс приложения Zero IDE.
// Управляет главным окном, циклом сообщений, меню и экземпляром редактора.

#pragma once

#include <windows.h>
#include <string>
#include <memory>
#include <filesystem>

#include "editor/editor_view.h"

namespace Giga::Project { class FileExplorer; }
namespace Giga::Terminal { class TerminalView; }

namespace Giga {

// Регистрация оконных классов Scintilla (включает класс "Scintilla").
// Предоставляется библиотекой scintilla (win32/ScintillaWin.cxx).
// Функция имеет C linkage (extern "C" в Scintilla.h).
// Компилируется статически, поэтому нет __declspec(dllimport).
extern "C" int Scintilla_RegisterClasses(void *hInstance);

class Application {
public:
    Application(HINSTANCE instance, int cmdShow);
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    // Инициализация: регистрация классов, создание окон, Scintilla.
    bool Initialize();

    // Запуск цикла сообщений. Возвращает код выхода из wParam сообщения WM_QUIT.
    int Run();

private:
    HINSTANCE instance_;
    int cmdShow_;

    HWND mainWnd_ = nullptr;
    HWND statusBar_ = nullptr;
    std::unique_ptr<Editor::EditorView> editor_;
    std::unique_ptr<Project::FileExplorer> explorer_;
    std::unique_ptr<Terminal::TerminalView> terminal_;
    bool explorerVisible_ = false;
    bool terminalVisible_ = false;
    static constexpr int kExplorerWidth = 240;
    static constexpr int kTerminalHeight = 180;

    HACCEL accelTable_ = nullptr;

    // Создание главного окна и дочерних элементов.
    bool CreateMainWindow();
    bool CreateStatusBar();
    bool CreateEditor();

    // Оконная процедура главного окна (static, для 등록 класса).
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // Обработка команд меню.
    void OnCommand(WORD commandId);

    // Файловые операции.
    void OnFileNew();
    void OnFileOpen();
    void OnFileSave();
    void OnFileSaveAs();
    void OnFileExit();

    // Обновление заголовка окна и строки состояния.
    void UpdateTitle();
    void UpdateStatusBar();

    // Установить редактору размер по размеру клиентской области.
    void ResizeEditor();

    // Раскладка: редактор + панель файлов (слева) + терминал (снизу) + строка состояния.
    void Layout();
    void ToggleExplorer();
    void ToggleTerminal();
    void LogLayoutState(const wchar_t* reason);
    bool OpenInEditor(const std::filesystem::path& path);
};

} // namespace Giga
