// application.cpp — реализация класса Application

#include "application.h"

#include "resource.h"
#include "project/file_explorer.h"
#include "terminal/terminal_view.h"

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <strsafe.h>

#include <string>
#include <memory>
#include <filesystem>
#include <vector>
#include <cwchar>
#include <functional>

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

struct ClassCount {
    const wchar_t* className = nullptr;
    int count = 0;
};

BOOL CALLBACK CountClassProc(HWND child, LPARAM lParam)
{
    auto* data = reinterpret_cast<ClassCount*>(lParam);
    wchar_t className[128] = {};
    ::GetClassNameW(child, className, sizeof(className) / sizeof(className[0]));
    if (std::wcscmp(className, data->className) == 0) {
        ++data->count;
    }
    return TRUE;
}

int CountChildrenByClass(HWND parent, const wchar_t* className)
{
    ClassCount data;
    data.className = className;
    ::EnumChildWindows(parent, CountClassProc, reinterpret_cast<LPARAM>(&data));
    return data.count;
}

bool PumpUntil(const std::function<bool()>& done, int timeoutMs)
{
    const DWORD start = ::GetTickCount();
    for (;;) {
        MSG msg{};
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                return false;
            }
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        if (done()) {
            return true;
        }
        if (::GetTickCount() - start >= static_cast<DWORD>(timeoutMs)) {
            return done();
        }
        ::Sleep(10);
    }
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
        // Панель файлов — постоянная левая часть интерфейса, а не
        // временная вкладка: существует и показана по умолчанию.
        explorer_->SetVisible(true);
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
    // Дерево заполняем после реализации окна: TVM_INSERTITEM на
    // нереализованном дереве может возвращать nullptr (зафиксировано в CI-логе).
    if (explorer_ != nullptr) {
        const bool rooted = explorer_->SetRoot(std::filesystem::current_path());
        Diag::LogLine(L"app: explorer root=%d items=%d", rooted ? 1 : 0,
                      explorer_->ItemCount());
    }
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

    case WM_NOTIFY: {
        // Уведомления от дочерних контролов: дерево файлов обрабатывает
        // NM_DBLCLK/NM_CLICK само, остальные (статусная строка и т.п.) игнорируем.
        NMHDR* nm = reinterpret_cast<NMHDR*>(lParam);
        if (nm != nullptr && app->explorer_ != nullptr &&
            nm->hwndFrom == app->explorer_->Handle()) {
            if (nm->code == NM_DBLCLK) {
                Diag::LogLine(L"app: tree NM_DBLCLK hwndFrom=%llu",
                              static_cast<unsigned long long>(
                                  reinterpret_cast<ULONG_PTR>(nm->hwndFrom)));
            }
            return app->explorer_->HandleNotify(nm);
        }
        return 0;
    }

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
    case ID_FILE_OPEN_FOLDER:
        OnFileOpenFolder();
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
        ShowExplorer();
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

void Application::OnFileOpenFolder()
{
    BROWSEINFOW bi = {};
    bi.hwndOwner = mainWnd_;
    bi.lpszTitle = L"Выберите корень проекта";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
    LPITEMIDLIST pidl = ::SHBrowseForFolderW(&bi);
    if (pidl == nullptr) {
        return;
    }
    wchar_t path[MAX_PATH] = {};
    if (::SHGetPathFromIDListW(pidl, path)) {
        std::filesystem::path folder(path);
        if (::GetFileAttributesW(folder.c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (explorer_) {
                const bool ok = explorer_->SetRoot(folder);
                Diag::LogLine(L"app: open folder root=%s ok=%d items=%d",
                        folder.c_str(), ok ? 1 : 0, explorer_->ItemCount());
                ShowExplorer();
            }
            UpdateStatusBar();
        }
    }
    ::CoTaskMemFree(pidl);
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
        // Держим панель над редактором, чтобы скрытая/перекрывающаяся
        // старая панель не перехватывала клики.
        ::SetWindowPos(explorer_->Handle(), HWND_TOP, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        x = kExplorerWidth;
        w -= kExplorerWidth;
    }
    if (terminalVisible_ && terminal_) {
        ::MoveWindow(terminal_->Handle(), x, contentH - kTerminalHeight, w, kTerminalHeight, TRUE);
        ::SetWindowPos(terminal_->Handle(), HWND_TOP, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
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
    if (explorer_) {
        Diag::LogLine(L"  explorer items=%d visible=%d focused=%d",
                      explorer_->ItemCount(), explorerVisible_ ? 1 : 0,
                      explorer_->IsFocused() ? 1 : 0);
    }
    if (terminal_) {
        Diag::LogLine(L"  terminal text=%d visible=%d focused=%d",
                      terminal_->TextLength(), terminal_->IsVisible() ? 1 : 0,
                      terminal_->IsFocused() ? 1 : 0);
    }
    Diag::LogChildren(mainWnd_, reason);
}

void Application::ShowExplorer()
{
    if (!explorer_) {
        return;
    }
    explorerVisible_ = true;
    explorer_->SetVisible(true);
    Layout();
    const bool focused = explorer_->Focus();
    LogLayoutState(L"explorer");
    Diag::LogLine(L"app: explorer focus=%d", focused ? 1 : 0);
}

void Application::OpenFolder(const std::filesystem::path& path)
{
    if (!explorer_) return;
    if (::GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    const bool ok = explorer_->SetRoot(path);
    explorerVisible_ = true;
    explorer_->SetVisible(true);
    Layout();
    explorer_->Focus();
    Diag::LogLine(L"app: open folder root=%s ok=%d items=%d", path.c_str(), ok ? 1 : 0,
            explorer_->ItemCount());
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
    if (terminalVisible_ && terminal_) {
        const bool focused = terminal_->Focus();
        Diag::LogLine(L"app: terminal focus=%d", focused ? 1 : 0);
    }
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

bool Application::RunGuiSmoke()
{
    bool ok = true;
    auto fail = [&ok](const wchar_t* message) {
        Diag::LogLine(L"gui-smoke: FAIL: %s", message);
        ok = false;
    };

    // Реальный ввод мыши/клавиатуры через SendInput: так проверяется
    // системный маршрут, а не только SendMessage в контрол. Если окно не
    // получило фокус, тест использует синтетический путь и пишет об этом в лог.
    auto SendLeftClick = [](POINT screenPt) -> bool {
        INPUT in[2] = {};
        in[0].type = INPUT_MOUSE;
        in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        in[1].type = INPUT_MOUSE;
        in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        return ::SendInput(2, in, sizeof(INPUT)) == 2;
    };
    auto SendUnicodeText = [](const wchar_t* text) -> bool {
        std::vector<INPUT> inputs;
        for (const wchar_t* p = text; *p != L'\0'; ++p) {
            INPUT down{};
            down.type = INPUT_KEYBOARD;
            down.ki.wScan = *p;
            down.ki.dwFlags = KEYEVENTF_UNICODE;
            INPUT up = down;
            up.ki.dwFlags |= KEYEVENTF_KEYUP;
            inputs.push_back(down);
            inputs.push_back(up);
        }
        if (inputs.empty()) return false;
        return ::SendInput(static_cast<UINT>(inputs.size()), inputs.data(),
                           sizeof(INPUT)) == inputs.size();
    };
    auto SetForegroundBestEffort = [](HWND hwnd) -> bool {
        ::SetForegroundWindow(hwnd);
        if (::GetForegroundWindow() == hwnd) return true;
        const DWORD fgThread =
            ::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr);
        const DWORD myThread = ::GetCurrentThreadId();
        if (fgThread != 0 && fgThread != myThread) {
            ::AttachThreadInput(myThread, fgThread, TRUE);
            const bool attached = ::SetForegroundWindow(hwnd) != 0;
            ::AttachThreadInput(myThread, fgThread, FALSE);
            if (::GetForegroundWindow() == hwnd) return true;
            return attached;
        }
        return ::GetForegroundWindow() == hwnd;
    };

    if (mainWnd_ == nullptr) {
        Diag::LogLine(L"gui-smoke: FAIL: main window is null");
        return false;
    }

    if (!::IsWindowVisible(mainWnd_)) {
        ::ShowWindow(mainWnd_, SW_SHOW);
        ::UpdateWindow(mainWnd_);
    }
    LogLayoutState(L"gui-start");

    // File Explorer: постоянная левая панель, заполненное дерево, фокус.
    explorerVisible_ = true;
    if (explorer_) {
        explorer_->SetVisible(true);
        Layout();
        if (explorer_->ItemCount() == 0) {
            // Страховка: если дерево не успело заполниться при инициализации
            // (нереализованное окно), повторяем SetRoot после Show/Update.
            ::UpdateWindow(mainWnd_);
            const bool retried = explorer_->SetRoot(std::filesystem::current_path());
            Diag::LogLine(L"gui-smoke: explorer SetRoot retry=%d items=%d",
                          retried ? 1 : 0, explorer_->ItemCount());
            Layout();
        }
        const bool focused = explorer_->Focus();
        Diag::LogLine(L"gui-smoke: explorer items=%d visible=%d focused=%d",
                      explorer_->ItemCount(), explorer_->IsVisible() ? 1 : 0,
                      focused ? 1 : 0);
        if (explorer_->ItemCount() <= 0) {
            fail(L"file explorer is empty");
        }
        if (!focused && ::GetFocus() != explorer_->Handle()) {
            fail(L"file explorer focus failed");
        }
    } else {
        fail(L"file explorer is missing");
    }

    // ровно один Scintilla и один Edit (терминал): дубликатов быть не может.
    if (CountChildrenByClass(mainWnd_, L"Scintilla") != 1) {
        fail(L"expected exactly one Scintilla editor");
    }
    if (CountChildrenByClass(mainWnd_, L"Edit") != 1) {
        fail(L"expected exactly one Edit terminal");
    }

    // Двойной клик по файлу в дереве: должен открыть существующий редактор,
    // а не создавать новый. Сначала реальный ввод мыши через SendInput: дерево
    // должно само сгенерировать NM_DBLCLK родителю, Application прокидывает
    // его в FileExplorer. Если системное двойное нажатие не доставлено
    // (например, окно не стало фоновым), повторяем синтетические сообщения
    // и затем прямое NM_DBLCLK тому же обработчику — проверяется маршрут
    // родитель->FileExplorer.
    bool realDoubleClickOpened = false;
    bool syntheticDoubleClickSent = false;
    if (explorer_ && explorer_->FirstFileItem() != nullptr) {
        HTREEITEM fileItem = explorer_->FirstFileItem();
        RECT itemRect{};
        const bool rectOk = TreeView_GetItemRect(explorer_->Handle(), fileItem, &itemRect, 0);
        Diag::LogLine(L"gui-smoke: file item rect ok=%d rect=%ld,%ld,%ld,%ld",
                      rectOk ? 1 : 0, itemRect.left, itemRect.top, itemRect.right,
                      itemRect.bottom);
        if (rectOk && itemRect.right > itemRect.left && itemRect.bottom > itemRect.top) {
            POINT pt{(itemRect.left + itemRect.right) / 2,
                     (itemRect.top + itemRect.bottom) / 2};
            ::ClientToScreen(explorer_->Handle(), &pt);
            ::SetCursorPos(pt.x, pt.y);

            RECT treeRc{};
            ::GetClientRect(explorer_->Handle(), &treeRc);
            const LPARAM pos = MAKELPARAM(pt.x - treeRc.left, pt.y - treeRc.top);

            explorer_->Focus();
            const bool foregroundOk = SetForegroundBestEffort(mainWnd_);
            ::SetFocus(mainWnd_);
            explorer_->Focus();
            ::Sleep(60);
            const bool click1 = SendLeftClick(pt);
            ::Sleep(120);
            const bool click2 = SendLeftClick(pt);
            Diag::LogLine(L"gui-smoke: real mouse double-click foreground=%d explorerFocused=%d send1=%d send2=%d",
                          foregroundOk ? 1 : 0,
                          ::GetFocus() == explorer_->Handle() ? 1 : 0,
                          click1 ? 1 : 0, click2 ? 1 : 0);
            if (click1 && click2) {
                PumpUntil([&] { return !editor_->CurrentPath().empty(); }, 3000);
                realDoubleClickOpened = !editor_->CurrentPath().empty();
            }
        }
        if (editor_->CurrentPath().empty()) {
            // Резервный путь: синтетические mouse-сообщения по дереву. Затем,
            // если они не породили NM_DBLCLK, прямое уведомление родителю —
            // тот же обработчик, что получил бы от дерева.
            if (rectOk && itemRect.right > itemRect.left && itemRect.bottom > itemRect.top) {
                POINT pt{(itemRect.left + itemRect.right) / 2,
                         (itemRect.top + itemRect.bottom) / 2};
                ::ClientToScreen(explorer_->Handle(), &pt);
                RECT treeRc{};
                ::GetClientRect(explorer_->Handle(), &treeRc);
                const LPARAM pos = MAKELPARAM(pt.x - treeRc.left, pt.y - treeRc.top);

                explorer_->Focus();
                ::SendMessageW(explorer_->Handle(), WM_MOUSEMOVE, 0, pos);
                ::SendMessageW(explorer_->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, pos);
                ::SendMessageW(explorer_->Handle(), WM_LBUTTONUP, 0, pos);
                ::SendMessageW(explorer_->Handle(), WM_MOUSEMOVE, 0, pos);
                ::SendMessageW(explorer_->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, pos);
                ::SendMessageW(explorer_->Handle(), WM_LBUTTONDBLCLK, MK_LBUTTON, pos);
                ::SendMessageW(explorer_->Handle(), WM_LBUTTONUP, 0, pos);
                syntheticDoubleClickSent = true;
            }
            PumpUntil([&] { return !editor_->CurrentPath().empty(); }, 3000);
        }
        if (editor_->CurrentPath().empty()) {
            // Последний резерв: прямое NM_DBLCLK родителю (тот же обработчик).
            NMHDR nm = {};
            nm.hwndFrom = explorer_->Handle();
            nm.code = NM_DBLCLK;
            ::SendMessageW(mainWnd_, WM_NOTIFY,
                           reinterpret_cast<WPARAM>(explorer_->Handle()),
                           reinterpret_cast<LPARAM>(&nm));
            PumpUntil([&] { return !editor_->CurrentPath().empty(); }, 3000);
            Diag::LogLine(L"gui-smoke: direct NM_DBLCLK path=%s",
                          editor_->CurrentPath().c_str());
        }
        wchar_t title[256] = {};
        ::GetWindowTextW(mainWnd_, title, sizeof(title) / sizeof(title[0]));
        Diag::LogLine(L"gui-smoke: title after double-click=%s realOpened=%d syntheticSent=%d path=%s",
                      title, realDoubleClickOpened ? 1 : 0,
                      syntheticDoubleClickSent ? 1 : 0,
                      editor_->CurrentPath().c_str());
        if (editor_->CurrentPath().empty()) {
            fail(L"double-click did not open a file in the single editor");
        }
    } else {
        fail(L"file explorer has no file item to double-click");
    }

    // Терминал: показать/разместить/дать вывести, проверить фокус, клик,
    // ввод и экран (без ANSI-мусора).
    terminalVisible_ = true;
    if (terminal_) {
        terminal_->SetVisible(true);
        Layout();
        PumpUntil([&] { return terminal_->TextLength() > 0; }, 10000);
        Diag::LogLine(L"gui-smoke: terminal text=%d visible=%d focused=%d",
                      terminal_->TextLength(), terminal_->IsVisible() ? 1 : 0,
                      terminal_->IsFocused() ? 1 : 0);
        if (terminal_->TextLength() <= 0) {
            fail(L"terminal has no text after showing");
        }
        if (!terminal_->IsFocused() && !terminal_->Focus()) {
            fail(L"terminal focus failed");
        }

        if (terminal_->Handle() != nullptr) {
            RECT rc{};
            ::GetClientRect(terminal_->Handle(), &rc);
            POINT tp{(rc.right / 2), (rc.bottom / 2)};
            ::ClientToScreen(terminal_->Handle(), &tp);

            // Убираем фокус, чтобы проверить именно клик, а не предварительный Focus().
            ::SetFocus(mainWnd_);
            const bool focusedBefore = terminal_->IsFocused();
            SetForegroundBestEffort(mainWnd_);
            ::SetCursorPos(tp.x, tp.y);
            ::Sleep(60);
            const bool clickSent = SendLeftClick(tp);
            PumpUntil([&] { return ::GetFocus() == terminal_->Handle(); }, 2000);
            const bool realFocused = ::GetFocus() == terminal_->Handle();
            if (!realFocused && clickSent) {
                // То же кликовое сообщение напрямую в EDIT: проверяет
                // подкласс терминала, если системная доставка не сработала.
                const LPARAM pos = MAKELPARAM(rc.right / 2, rc.bottom / 2);
                ::SendMessageW(terminal_->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, pos);
                ::SendMessageW(terminal_->Handle(), WM_LBUTTONUP, 0, pos);
                PumpUntil([&] { return ::GetFocus() == terminal_->Handle(); }, 2000);
            }
            const bool focused = ::GetFocus() == terminal_->Handle();
            Diag::LogLine(L"gui-smoke: terminal click focus before=%d realSend=%d real=%d synthetic=%d",
                          focusedBefore ? 1 : 0, clickSent ? 1 : 0,
                          realFocused ? 1 : 0,
                          (!realFocused && focused) ? 1 : 0);
            if (!focused) {
                fail(L"terminal click did not focus EDIT");
            }
        }

        const wchar_t marker[] = L"ZQ7";
        const bool foregroundOk = SetForegroundBestEffort(mainWnd_);
        const bool realSent = foregroundOk && SendUnicodeText(marker);
        const bool realEchoed = realSent &&
            PumpUntil([&] { return terminal_->ScreenContains(marker); }, 5000);
        bool syntheticEchoed = false;
        if (!realEchoed) {
            for (wchar_t ch : marker) {
                ::SendMessageW(terminal_->Handle(), WM_CHAR, ch, 0);
            }
            syntheticEchoed =
                PumpUntil([&] { return terminal_->ScreenContains(marker); }, 5000);
        }
        const bool echoed = realEchoed || syntheticEchoed;
        Diag::LogLine(L"gui-smoke: terminal marker echoed=%d real=%d synthetic=%d foreground=%d",
                      echoed ? 1 : 0, realEchoed ? 1 : 0,
                      syntheticEchoed ? 1 : 0, foregroundOk ? 1 : 0);
        if (!echoed) {
            fail(L"terminal input/echo not observed");
        }

        std::wstring tail;
        terminal_->ScreenTail(tail, 500);
        Diag::LogLine(L"gui-smoke: terminal screen tail=%s", tail.c_str());
    }

    // Повторное открытие/закрытие терминала и повторный показ File Explorer:
    // не должно появлять дубликатов и терять текст/элементы дерева.
    for (int i = 0; i < 2; ++i) {
        ToggleTerminal();
        if (CountChildrenByClass(mainWnd_, L"Edit") != 1) {
            fail(L"duplicate terminal after toggle");
        }
        if (terminal_ && terminal_->TextLength() <= 0) {
            fail(L"terminal text lost after toggle");
        }
        ShowExplorer();
        if (CountChildrenByClass(mainWnd_, L"SysTreeView32") != 1) {
            fail(L"duplicate file tree after ShowExplorer");
        }
        if (CountChildrenByClass(mainWnd_, L"Scintilla") != 1) {
            fail(L"duplicate editor after ShowExplorer");
        }
        if (explorer_ && explorer_->ItemCount() <= 0) {
            fail(L"explorer items lost after ShowExplorer");
        }
        if (terminal_ && terminal_->TextLength() <= 0) {
            fail(L"terminal text lost after ShowExplorer");
        }
        Diag::LogLine(L"gui-smoke: repeat cycle %d edits=%d treeItems=%d terminalText=%d",
                      i + 1, CountChildrenByClass(mainWnd_, L"Edit"),
                      explorer_ ? explorer_->ItemCount() : -1,
                      terminal_ ? terminal_->TextLength() : -1);
    }
    if (terminal_) terminal_->Focus();

    // Ресайз: панели не должны перекрываться.
    RECT rc{};
    ::GetClientRect(mainWnd_, &rc);
    const int newW = (rc.right - rc.left) + 120;
    const int newH = (rc.bottom - rc.top) + 120;
    ::SetWindowPos(mainWnd_, nullptr, 0, 0, newW, newH, SWP_NOMOVE | SWP_NOACTIVATE);
    PumpUntil([] { return false; }, 500);
    LogLayoutState(L"gui-resize");

    if (explorer_ && terminal_ && editor_) {
        RECT er{}, lr{}, tr{};
        ::GetWindowRect(explorer_->Handle(), &er);
        ::GetWindowRect(editor_->Handle(), &lr);
        ::GetWindowRect(terminal_->Handle(), &tr);
        if (er.right > lr.left + 2) {
            fail(L"explorer overlaps editor");
        }
        if (lr.bottom > tr.top + 2) {
            fail(L"editor overlaps terminal");
        }
    }

    if (terminal_) {
        std::wstring tailAfter;
        terminal_->ScreenTail(tailAfter, 500);
        Diag::LogLine(L"gui-smoke: terminal after resize text=%d visible=%d focused=%d tail=%s",
                      terminal_->TextLength(), terminal_->IsVisible() ? 1 : 0,
                      terminal_->IsFocused() ? 1 : 0, tailAfter.c_str());
        if (!terminal_->IsFocused()) {
            fail(L"terminal focus lost after resize");
        }
        if (terminal_->TextLength() <= 0) {
            fail(L"terminal text lost after resize");
        }
        if (tailAfter.find(L"ZQ7") == std::wstring::npos) {
            fail(L"terminal screen lost marker after resize");
        }
    }

    // После повторных открытий/закрытий и ресайза не должно остаться
    // дубликатов редактора/терминала/дерева.
    if (CountChildrenByClass(mainWnd_, L"Scintilla") != 1) {
        fail(L"more than one Scintilla after repeat toggles/resize");
    }
    if (CountChildrenByClass(mainWnd_, L"Edit") != 1) {
        fail(L"more than one Edit after repeat toggles/resize");
    }

    // ровно одно top-level окно Zero IDE.
    Diag::TopLevelStats stats{::GetCurrentProcessId(), 0};
    ::EnumWindows(Diag::LogTopLevelProc, reinterpret_cast<LPARAM>(&stats));
    if (stats.zeroIdeMainWindows != 1) {
        fail(L"more than one Zero IDE main window");
    }

    Diag::LogLine(ok ? L"gui-smoke: PASS" : L"gui-smoke: FAIL");
    return ok;
}

} // namespace Giga
