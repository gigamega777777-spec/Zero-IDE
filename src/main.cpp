// main.cpp — точка входа WinMain для Zero IDE (Windows)

#include <windows.h>

#include <cwchar>
#include <functional>

#include "core/application.h"
#include "core/log.h"

namespace {

// Минимальный цикл сообщений для selftest: вывод терминала приходит в
// отдельный поток, а WM_TERM_DATA (дозапись в EDIT/транскрипт) нужен пул.
bool PumpUntil(const std::function<bool()>& done, DWORD timeoutMs)
{
    const DWORD start = ::GetTickCount();
    for (;;) {
        MSG msg = {};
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
        if (::GetTickCount() - start >= timeoutMs) {
            return done();
        }
        ::Sleep(20);
    }
}

bool RunSelfTest(Giga::Application& app)
{
    using namespace Giga::Diag;

    LogLine(L"selftest: build=%s", kBuildId);
    const bool font = app.FontAvailable();
    LogLine(L"selftest: fontAvailable=%d", font ? 1 : 0);
    if (!font) {
        return false;
    }

    const bool output = PumpUntil([&] { return app.TerminalHasOutput(); }, 15000);
    LogLine(L"selftest: initialOutput=%d", output ? 1 : 0);
    if (!output) {
        return false;
    }

    // Проверяем и ввод, и вывод: команда собирает маркер из частей, поэтому
    // эхо ввода (где маркер целиком не встречается) не даёт ложноположительный
    // результат, а вывод команды — отдельная строка с маркером.
    const std::wstring command = L"Write-Output ('ZERO_' + 'SELFTEST_' + 'OK')";
    if (!app.SendTerminalText(command)) {
        LogLine(L"selftest: send failed (pty not running)");
        return false;
    }
    // Отправляем Enter отдельно после короткой паузы: в один write PSReadLine
    // иногда теряет/склеивает Enter, и команда не выполняется.
    PumpUntil([] { return false; }, 300);
    if (!app.SendTerminalText(L"\r")) {
        LogLine(L"selftest: send Enter failed");
        return false;
    }

    auto markerFound = [&] { return app.TerminalContainsSanitized(L"ZERO_SELFTEST_OK"); };
    bool echoed = PumpUntil(markerFound, 8000);
    if (!echoed) {
        LogLine(L"selftest: retrying Enter");
        app.SendTerminalText(L"\r");
        echoed = PumpUntil(markerFound, 20000);
    }
    LogLine(L"selftest: markerFound=%d", echoed ? 1 : 0);
    if (!echoed) {
        wchar_t tail[2048] = {};
        app.TerminalTailSanitized(tail, 2048);
        LogLine(L"selftest: transcriptTail=%s", tail);
    }
    return echoed;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance,
                    HINSTANCE hPrevInstance,
                    PWSTR pCmdLine,
                    int nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);

    // Необязательный режим для CI/диагностики: проверяет шрифт, ConPTY и
    // круг "ввод -> вывод" и завершается с кодом 0/1/2 без цикла сообщений.
    if (std::wcsstr(pCmdLine, L"--selftest") != nullptr) {
        Giga::Application app(hInstance, SW_HIDE);
        if (!app.Initialize()) {
            Giga::Diag::LogLine(L"selftest: initialize failed");
            return 2;
        }
        const bool ok = RunSelfTest(app);
        Giga::Diag::LogLine(ok ? L"selftest: PASS" : L"selftest: FAIL");
        return ok ? 0 : 1;
    }

    Giga::Application app(hInstance, nCmdShow);

    if (!app.Initialize()) {
        ::MessageBoxW(nullptr,
                      L"Не удалось инициализировать Zero IDE.",
                      L"Ошибка запуска",
                      MB_OK | MB_ICONERROR);
        return 1;
    }

    return app.Run();
}
