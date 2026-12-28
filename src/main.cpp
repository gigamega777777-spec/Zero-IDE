// main.cpp — точка входа WinMain для Giga IDE (Windows)

#include <windows.h>

#include "core/application.h"

int WINAPI wWinMain(HINSTANCE hInstance,
                    HINSTANCE hPrevInstance,
                    PWSTR pCmdLine,
                    int nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(pCmdLine);

    Giga::Application app(hInstance, nCmdShow);

    if (!app.Initialize()) {
        ::MessageBoxW(nullptr,
                      L"Не удалось инициализировать Giga IDE.",
                      L"Ошибка запуска",
                      MB_OK | MB_ICONERROR);
        return 1;
    }

    return app.Run();
}
