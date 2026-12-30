// application.cpp — реализация класса Application

#include "application.h"

#include "resource.h"
#include "project/file_explorer.h"
#include "terminal/terminal_view.h"

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <strsafe.h>

#include <string>
#include <memory>
#include <filesystem>
#include <vector>

#include "core/log.h"
#include "core/fonts.h"

namespace Giga {

namespace {

const wchar_t kMainWindowClass[] = L"ZeroIDE.MainWindow";

// Идентификатор пользовательских данных окна, в котором храним указатель на Application.
constexpr intptr_t kGwlpUserDataApp = 0;

// Встраиваемый TTF регистрируется через AddFontResourceEx с временной копией
// в %TEMP%: этот API принимает путь, а не память, и стабильно связывается
// с gdi32. Файл удаляется в деструкторе Application.
bool WriteTempFont(const std::vector<unsigned char>& data, std::wstring& path)
{
    wchar_t temp[MAX_PATH] = {};
    const DWORD n = ::GetTempPathW(MAX_PATH, temp);
    if (n == 0 || n >= MAX_PATH) {
        return false;
    }
    path = std::wstring(temp) + L"ZeroIDE-font-" + std::to_wstring(::GetCurrentProcessId()) + L".ttf";

    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const bool ok = ::WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) != 0
                    && written == data.size();
    ::CloseHandle(h);
    if (!ok) {
        ::DeleteFileW(path.c_str());
        path.clear();
    }
    return ok;
}

bool LoadFontResource(HINSTANCE instance, std::vector<unsigned char>& data)
{
    const HRSRC resource = ::FindResourceW(
        instance, MAKEINTRESOURCEW(IDR_FONT_JETBRAINSMONO), MAKEINTRESOURCEW(RT_RCDATA));
    if (resource == nullptr) {
        return false;
    }
    const DWORD size = ::SizeofResource(instance, resource);
    if (size == 0) {
        ::FreeResource(resource);
        return false;
    }
    const HGLOBAL dataHandle = ::LoadResource(instance, resource);
    if (dataHandle == nullptr) {
        ::FreeResource(resource);
        return false;
    }
    const void* ptr = ::LockResource(dataHandle);
    if (ptr == nullptr) {
        ::FreeResource(resource);
        return false;
    }
    data.assign(static_cast<const unsigned char*>(ptr),
                static_cast<const unsigned char*>(ptr) + size);
    ::FreeResource(resource);
    return true;
}

void LoadEditorFont(HINSTANCE instance, std::wstring& fontTempPath)
{
    fontTempPath.clear();

    std::vector<unsigned char> data;
    if (LoadFontResource(instance, data)) {
        std::wstring temp;
        if (WriteTempFont(data, temp)) {
            if (::AddFontResourceExW(temp.c_str(), FR_PRIVATE, nullptr) != 0) {
                fontTempPath = temp;
                if (Diag::FontFamilyAvailable(L"JetBrains Mono")) {
                    Diag::LogLine(L"font: embedded JetBrains Mono registered (temp copy)");
                } else {
                    Diag::LogLine(L"font: embedded JetBrains Mono registered (temp copy, family not selected)");
                }
                return;
            }
            Diag::LogLine(L"font: AddFontResourceExW(temp) failed: %lu", ::GetLastError());
            ::DeleteFileW(temp.c_str());
        } else {
            Diag::LogLine(L"font: temp font file failed: %lu", ::GetLastError());
        }
    } else {
        Diag::LogLine(L"font: embedded font resource not found");
    }

    // Фолбэк: TTF рядом с exe (полезно для локальной сборки/отладки).
    wchar_t exePath[MAX_PATH] = {};
    const DWORD n = ::GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        Diag::LogLine(L"font: exe path unavailable");
        return;
    }
    const std::filesystem::path fontPath =
        std::filesystem::path(exePath).parent_path() / L"JetBrainsMono-Regular.ttf";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(fontPath, ec)) {
        Diag::LogLine(L"font: bundled font not found: %s", fontPath.c_str());
        return;
    }
    if (::AddFontResourceExW(fontPath.c_str(), FR_PRIVATE, nullptr) == 0) {
        Diag::LogLine(L"font: AddFontResourceEx failed: %lu", ::GetLastError());
        return;
    }
    Diag::LogLine(L"font: registered beside exe: %s", fontPath.c_str());
}

} // namespace

Application::Application(HINSTANCE instance, int cmdShow)
    : instance_(instance)
    , cmdShow_(cmdShow)
{
}

bool Application::FontAvailable() const
{
    return Diag::FontFamilyAvailable(L"JetBrains Mono");
}

bool Application::TerminalHasOutput() const
{
    return terminal_ != nullptr && terminal_->HasOutput();
}

bool Application::TerminalContains(const wchar_t* needle) const
{
    return terminal_ != nullptr && terminal_->Contains(needle);
}

bool Application::TerminalContainsLine(const wchar_t* line) const
{
    return terminal_ != nullptr && terminal_->ContainsLine(line);
}

bool Application::TerminalContainsSanitized(const wchar_t* needle) const
{
    return terminal_ != nullptr && terminal_->ContainsSanitized(needle);
}

void Application::TerminalTailSanitized(wchar_t* buf, int cch) const
{
    if (terminal_ != nullptr) {
        terminal_->TerminalTailSanitized(buf, cch);
        return;
    }
    if (buf != nullptr && cch > 0) {
        buf[0] = L'\0';
    }
}

bool Application::SendTerminalText(const std::wstring& text)
{
    return terminal_ != nullptr && terminal_->SendText(text);
}

Application::~Application()
{
    // Сначала уничтожаем дочерние панели (их HWND — дети главного окна),
    // затем само главное окно, чтобы не разрушать один HWND дважды.
    explorer_.reset();
    terminal_.reset();
    editor_.reset();

    if (mainWnd_ != nullptr) {
        ::DestroyWindow(mainWnd_);
        mainWnd_ = nullptr;
    }
    if (!fontTempPath_.empty()) {
        ::RemoveFontResourceExW(fontTempPath_.c_str(), FR_PRIVATE, nullptr);
        ::DeleteFileW(fontTempPath_.c_str());
        fontTempPath_.clear();
    }
    if (accelTable_ != nullptr) {
        ::DestroyAcceleratorTable(accelTable_);
        accelTable_ = nullptr;
    }
}

bool Application::Initialize()
{
    Diag::LogInit();
    Diag::LogLine(L"app: init start build=%s", Diag::kBuildId);
    LoadEditorFont(instance_, fontTempPath_);

    // 0. Инициализируем Common Controls (требуется для STATUSCLASSNAME / строка состояния).
    INITCOMMONCONTROLSEX icc = {};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES;
    ::InitCommonControlsEx(&icc);

    // 1. Регистрируем оконные классы Scintilla (включает класс "Scintilla").
    if (!Scintilla_RegisterClasses(instance_)) {
        return false;
    }

    // 2. Загружаем таблицу акселераторов.
    accelTable_ = ::LoadAcceleratorsW(instance_, MAKEINTRESOURCEW(IDR_MAINACCEL));

    // 3. Создаём главное окно.
    if (!CreateMainWindow()) {
        return false;
    }

    // 4. Создаём строку состояния.
    if (!CreateStatusBar()) {
        return false;
    }

    // 5. Создаём редактор.
    if (!CreateEditor()) {
        return false;
    }

    // 5b. Панель файлов (дерево) и терминал — по умолчанию скрыты.
    explorer_ = std::make_unique<Project::FileExplorer>(
        mainWnd_, instance_,
        [this](const std::filesystem::path& p) { return OpenInEditor(p); });
    if (explorer_ != nullptr) {
        explorer_->SetRoot(std::filesystem::current_path());
        explorer_->SetVisible(false);
        Diag::LogLine(L"app: explorer created");
    } else {
        Diag::LogLine(L"app: explorer creation failed");
    }
    terminal_ = std::make_unique<Terminal::TerminalView>(mainWnd_, instance_);
    if (terminal_ != nullptr) {
        terminal_->SetVisible(false);
        if (!terminal_->Start()) {
            Diag::LogLine(L"app: terminal start failed");
        }
    } else {
        Diag::LogLine(L"app: terminal creation failed");
    }

    // 6. Показываем окно.
    ::ShowWindow(mainWnd_, cmdShow_);
    ::UpdateWindow(mainWnd_);

    UpdateTitle();
    UpdateStatusBar();

    Diag::LogLine(L"app: initialized");
    LogLayoutState(L"init");
    Diag::LogTopLevelWindows(L"init");

    return true;
}

int Application::Run()
{
    MSG msg = {};
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!::TranslateAcceleratorW(mainWnd_, accelTable_, &msg)) {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
    }
    return static_cast<int>(msg.wParam);
}

bool Application::CreateMainWindow()
{
    WNDCLASSEXW wcex = {};
    wcex.cbSize = sizeof(WNDCLASSEXW);
    wcex.style = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc = Application::WndProc;
    wcex.hInstance = instance_;
    wcex.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wcex.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wcex.lpszMenuName = MAKEINTRESOURCEW(IDR_MAINMENU);
    wcex.lpszClassName = kMainWindowClass;
    wcex.hIcon = ::LoadIconW(nullptr, IDI_APPLICATION);
    wcex.hIconSm = ::LoadIconW(nullptr, IDI_APPLICATION);

    if (!::RegisterClassExW(&wcex)) {
        return false;
    }

    mainWnd_ = ::CreateWindowW(
        kMainWindowClass,
        L"Zero IDE",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        1200, 800,
        nullptr,
        nullptr,
        instance_,
        this); // передаём this в lpCreateParams

    return mainWnd_ != nullptr;
}

bool Application::CreateStatusBar()
{
    // Создаём простую строку состояния как дочернее окно STATUSCLASSNAME.
    // Требует подключения Comctl32 (стандартная системная библиотека Windows).
    statusBar_ = ::CreateWindowW(
        STATUSCLASSNAME,
        L"Готово",
        WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0,
        mainWnd_,
        reinterpret_cast<HMENU>(IDC_STATUSBAR),
        instance_,
        nullptr);

    return statusBar_ != nullptr;
}

bool Application::CreateEditor()
{
    editor_ = std::make_unique<Editor::EditorView>(mainWnd_, instance_, IDC_EDITOR);
    return editor_ != nullptr && editor_->Handle() != nullptr;
}

LRESULT CALLBACK Application::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_CREATE) {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        Application* app = static_cast<Application*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return 0;
    }

    Application* app = reinterpret_cast<Application*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app == nullptr) {
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
    case WM_SIZE:
        app->Layout();
        return 0;

    case WM_COMMAND:
        app->OnCommand(static_cast<WORD>(LOWORD(wParam)));
        return 0;

    case WM_NOTIFY:
        // Уведомления от строки состояния и других контролов.
        return 0;

    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;

    default:
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void Application::OnCommand(WORD commandId)
{
    switch (commandId) {
    case ID_FILE_NEW:
        OnFileNew();
        break;
    case ID_FILE_OPEN:
        OnFileOpen();
        break;
    case ID_FILE_SAVE:
        OnFileSave();
        break;
    case ID_FILE_SAVE_AS:
        OnFileSaveAs();
        break;
    case ID_FILE_EXIT:
        OnFileExit();
        break;
    case ID_EDIT_UNDO:
        if (editor_) {
            ::SendMessageW(editor_->Handle(), SCI_UNDO, 0, 0);
        }
        break;
    case ID_EDIT_REDO:
        if (editor_) {
            ::SendMessageW(editor_->Handle(), SCI_REDO, 0, 0);
        }
        break;
    case ID_EDIT_CUT:
        if (editor_) {
            ::SendMessageW(editor_->Handle(), SCI_CUT, 0, 0);
        }
        break;
    case ID_EDIT_COPY:
        if (editor_) {
            ::SendMessageW(editor_->Handle(), SCI_COPY, 0, 0);
        }
        break;
    case ID_EDIT_PASTE:
        if (editor_) {
            ::SendMessageW(editor_->Handle(), SCI_PASTE, 0, 0);
        }
        break;
    case ID_EDIT_SELECT_ALL:
        if (editor_) {
            ::SendMessageW(editor_->Handle(), SCI_SELECTALL, 0, 0);
        }
        break;
    case ID_VIEW_TOGGLE_LINENUMBERS:
        if (editor_) {
            editor_->SetLineNumbersVisible(!editor_->IsLineNumbersVisible());
        }
        break;
    case ID_VIEW_TOGGLE_WRAP:
        if (editor_) {
            editor_->SetWordWrap(!editor_->IsWordWrap());
        }
        break;
    case ID_VIEW_TOGGLE_EXPLORER:
        ToggleExplorer();
        break;
    case ID_VIEW_TOGGLE_TERMINAL:
        ToggleTerminal();
        break;
    case ID_HELP_LOG: {
        const std::wstring path = Diag::LogPath();
        if (::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ::ShellExecuteW(mainWnd_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else {
            ::MessageBoxW(mainWnd_, (L"Журнал ещё не создан:\n" + path).c_str(),
                          L"Журнал", MB_OK | MB_ICONINFORMATION);
        }
        break;
    }
    case ID_HELP_ABOUT: {
        wchar_t about[600] = {};
        ::StringCchPrintfW(about, sizeof(about) / sizeof(about[0]),
                           L"Zero IDE — минималистичная среда разработчика.\n"
                           L"Стек: C++17, Win32 API, Scintilla + Lexilla.\n"
                           L"Build: %s",
                           Diag::kBuildId);
        ::MessageBoxW(mainWnd_, about, L"О программе",
                      MB_OK | MB_ICONINFORMATION);
        break;
    }
    default:
        break;
    }

    UpdateStatusBar();
}

void Application::OnFileNew()
{
    if (editor_) {
        editor_->SetText(std::string());
        editor_->SetCurrentPath(std::filesystem::path());
        editor_->MarkSaved();
        editor_->DetectLexerFromPath();
    }
    UpdateTitle();
    UpdateStatusBar();
}

void Application::OnFileOpen()
{
    if (!editor_) {
        return;
    }

    wchar_t fileName[MAX_PATH] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(OPENFILENAMEW);
    ofn.hwndOwner = mainWnd_;
    ofn.hInstance = instance_;
    ofn.lpstrFilter = L"Все поддерживаемые файлы\0*.html;*.htm;*.css;*.js;*.ts;*.jsx;*.tsx;*.py\0"
                      L"HTML\0*.html;*.htm\0"
                      L"CSS\0*.css\0"
                      L"JavaScript\0*.js;*.jsx\0"
                      L"TypeScript\0*.ts;*.tsx\0"
                      L"Python\0*.py;*.pyw\0"
                      L"Все файлы\0*.*\0";
    ofn.lpstrFile = fileName;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

    if (::GetOpenFileNameW(&ofn)) {
        std::filesystem::path path(fileName);
        if (editor_->OpenFile(path)) {
            UpdateTitle();
            UpdateStatusBar();
        } else {
            ::MessageBoxW(mainWnd_, L"Не удалось открыть файл.", L"Ошибка",
                          MB_OK | MB_ICONERROR);
        }
    }
}

void Application::OnFileSave()
{
    if (!editor_) {
        return;
    }

    if (editor_->SaveFile()) {
        UpdateTitle();
        UpdateStatusBar();
    } else {
        // Если нет текущего пути, переходим к "Сохранить как".
        OnFileSaveAs();
    }
}

void Application::OnFileSaveAs()
{
    if (!editor_) {
        return;
    }

    wchar_t fileName[MAX_PATH] = L"";
    if (editor_->CurrentPath().has_filename()) {
        ::StringCchCopyW(fileName, MAX_PATH, editor_->CurrentPath().wstring().c_str());
    }

    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(OPENFILENAMEW);
    ofn.hwndOwner = mainWnd_;
    ofn.hInstance = instance_;
    ofn.lpstrFilter = L"Все файлы\0*.*\0"
                      L"HTML\0*.html;*.htm\0"
                      L"CSS\0*.css\0"
                      L"JavaScript\0*.js\0"
                      L"TypeScript\0*.ts\0"
                      L"Python\0*.py\0";
    ofn.lpstrFile = fileName;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT;
    ofn.lpstrDefExt = L"txt";

    if (::GetSaveFileNameW(&ofn)) {
        std::filesystem::path path(fileName);
        if (editor_->SaveFileAs(path)) {
            UpdateTitle();
            UpdateStatusBar();
        } else {
            ::MessageBoxW(mainWnd_, L"Не удалось сохранить файл.", L"Ошибка",
                          MB_OK | MB_ICONERROR);
        }
    }
}

void Application::OnFileExit()
{
    ::PostMessageW(mainWnd_, WM_CLOSE, 0, 0);
}

void Application::UpdateTitle()
{
    if (mainWnd_ == nullptr || !editor_) {
        return;
    }

    wchar_t title[256];
    std::wstring fileName;

    if (editor_->CurrentPath().empty()) {
        fileName = L"безымянный";
    } else {
        fileName = editor_->CurrentPath().filename().wstring();
    }

    if (editor_->IsModified()) {
        fileName += L"*";
    }

    ::StringCchPrintfW(title, 256, L"%s — Zero IDE", fileName.c_str());
    ::SetWindowTextW(mainWnd_, title);
}

void Application::UpdateStatusBar()
{
    if (statusBar_ == nullptr || !editor_) {
        return;
    }

    wchar_t text[256];
    int line = static_cast<int>(::SendMessageW(editor_->Handle(), SCI_LINEFROMPOSITION,
                                                ::SendMessageW(editor_->Handle(), SCI_GETCURRENTPOS, 0, 0), 0)) + 1;
    int col = static_cast<int>(::SendMessageW(editor_->Handle(), SCI_GETCOLUMN,
                                               ::SendMessageW(editor_->Handle(), SCI_GETCURRENTPOS, 0, 0), 0)) + 1;

    ::StringCchPrintfW(text, 256, L"Строка %d, Столбец %d   |   %s   |   build %s",
                       line, col,
                       editor_->IsModified() ? L"изменён" : L"сохранён",
                       Diag::kBuildId);

    ::SendMessageW(statusBar_, SB_SETTEXT, 0, reinterpret_cast<LPARAM>(text));
}

void Application::ResizeEditor()
{
    if (mainWnd_ == nullptr || !editor_) {
        return;
    }

    RECT clientRect = {};
    ::GetClientRect(mainWnd_, &clientRect);

    // Высота строки состояния (если есть).
    int statusHeight = 0;
    if (statusBar_ != nullptr) {
        RECT sbRect = {};
        ::GetWindowRect(statusBar_, &sbRect);
        statusHeight = sbRect.bottom - sbRect.top;
    }

    ::MoveWindow(editor_->Handle(),
                 0, 0,
                 clientRect.right - clientRect.left,
                 clientRect.bottom - clientRect.top - statusHeight,
                 TRUE);
}

void Application::Layout()
{
    if (mainWnd_ == nullptr) return;

    RECT rc = {};
    ::GetClientRect(mainWnd_, &rc);
    const int clientW = rc.right - rc.left;
    const int clientH = rc.bottom - rc.top;
    const int statusH = 20;
    const int contentH = clientH - statusH; // область выше строки состояния

    int x = 0, w = clientW, h = contentH;

    if (explorerVisible_ && explorer_) {
        ::MoveWindow(explorer_->Handle(), 0, 0, kExplorerWidth, contentH, TRUE);
        x = kExplorerWidth;
        w -= kExplorerWidth;
    }
    if (terminalVisible_ && terminal_) {
        ::MoveWindow(terminal_->Handle(), x, contentH - kTerminalHeight, w, kTerminalHeight, TRUE);
        h -= kTerminalHeight;
        terminal_->ResizeTerminal();
    }
    if (editor_) {
        ::MoveWindow(editor_->Handle(), x, 0, w, h, TRUE);
    }
    if (statusBar_ != nullptr) {
        ::MoveWindow(statusBar_, 0, contentH, clientW, statusH, TRUE);
        ::SendMessageW(statusBar_, WM_SIZE, 0, 0);
    }

    // Принудительная перерисовка клиентской области, чтобы при
    // показе/скрытии панелей не оставалось визуальных артефактов
    // (дублирование редактора).
    ::InvalidateRect(mainWnd_, nullptr, TRUE);
    ::UpdateWindow(mainWnd_);
}

void Application::LogLayoutState(const wchar_t* reason)
{
    if (mainWnd_ == nullptr) {
        return;
    }
    RECT rc{};
    ::GetClientRect(mainWnd_, &rc);
    Diag::LogLine(L"layout(%s): client=%ldx%ld explorer=%d terminal=%d",
                  reason, static_cast<long>(rc.right), static_cast<long>(rc.bottom),
                  explorerVisible_ ? 1 : 0, terminalVisible_ ? 1 : 0);

    auto logChild = [](const wchar_t* name, HWND h) {
        if (h == nullptr) {
            Diag::LogLine(L"  %s: null", name);
            return;
        }
        RECT r{};
        if (::GetWindowRect(h, &r)) {
            Diag::LogLine(L"  %s hwnd=%llu rect=(%ld,%ld,%ld,%ld)", name,
                          static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(h)),
                          static_cast<long>(r.left), static_cast<long>(r.top),
                          static_cast<long>(r.right), static_cast<long>(r.bottom));
        }
    };
    logChild(L"editor", editor_ ? editor_->Handle() : nullptr);
    logChild(L"explorer", explorer_ ? explorer_->Handle() : nullptr);
    logChild(L"terminal", terminal_ ? terminal_->Handle() : nullptr);
    Diag::LogChildren(mainWnd_, reason);
}

void Application::ToggleExplorer()
{
    explorerVisible_ = !explorerVisible_;
    if (explorer_) {
        explorer_->SetVisible(explorerVisible_);
        if (explorerVisible_ && explorer_->Handle() != nullptr) {
            ::SetFocus(explorer_->Handle());
        }
    }
    Layout();
    LogLayoutState(L"explorer");
    Diag::LogTopLevelWindows(L"explorer");
    ::RedrawWindow(mainWnd_, nullptr, nullptr,
                   RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
}

void Application::ToggleTerminal()
{
    terminalVisible_ = !terminalVisible_;
    if (terminal_) {
        terminal_->SetVisible(terminalVisible_);
        if (terminalVisible_ && terminal_->Handle() != nullptr) {
            ::SetFocus(terminal_->Handle());
        }
    }
    Layout();
    LogLayoutState(L"terminal");
    Diag::LogTopLevelWindows(L"terminal");
    ::RedrawWindow(mainWnd_, nullptr, nullptr,
                   RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
}

bool Application::OpenInEditor(const std::filesystem::path& path)
{
    if (!editor_) return false;
    if (editor_->OpenFile(path)) {
        UpdateTitle();
        UpdateStatusBar();
        return true;
    }
    ::MessageBoxW(mainWnd_, L"Не удалось открыть файл.", L"Ошибка",
                  MB_OK | MB_ICONERROR);
    return false;
}

} // namespace Giga
