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

    // Проверяем ввод/вывод простой командой: эхо содержит команду, но не
    // имя компьютера, поэтому вывод ($env:COMPUTERNAME) — уникальный маркер.
    std::wstring host;
    wchar_t hostBuf[256] = {};
    DWORD hostLen = 256;
    if (::GetComputerNameW(hostBuf, &hostLen) != 0 && hostLen > 0) {
        host.assign(hostBuf, hostLen);
    } else {
        host = L"ZERO_SELFTEST_HOST";
    }
    const std::wstring command = L"echo $env:COMPUTERNAME";
    // Сначала смотрим сырой транскрипт ConPTY: имя хоста там есть, даже если
    // PSReadLine перерисовывает строку курсорными последовательностями и
    // экранный буфер временно его перезаписывает. Потом — экранный буфер.
    auto found = [&] {
        return app.TerminalContains(host.c_str()) ||
               app.TerminalContainsSanitized(host.c_str());
    };

    bool ok = false;
    const wchar_t* terminators[] = { L"\r", L"\n", L"\r\n" };
    for (const wchar_t* term : terminators) {
        // Ctrl+C очищает текущую строку, чтобы не копить лишние символы
        // от предыдущего варианта терминатора.
        app.SendTerminalText(L"\x03");
        PumpUntil([] { return false; }, 200);
        if (!app.SendTerminalText(command)) {
            break;
        }
        PumpUntil([] { return false; }, 300);
        if (!app.SendTerminalText(term)) {
            break;
        }
        ok = PumpUntil(found, 6000);
        if (ok) {
            break;
        }
        LogLine(L"selftest: terminator failed, trying next");
    }
    LogLine(L"selftest: markerFound=%d", ok ? 1 : 0);
    if (!ok) {
        wchar_t tail[2048] = {};
        app.TerminalTailSanitized(tail, 2048);
        LogLine(L"selftest: transcriptTail=%s", tail);
    }
    return ok;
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
    if (std::wcsstr(pCmdLine, L"--gui-smoke") != nullptr) {
        Giga::Application app(hInstance, SW_SHOW);
        if (!app.Initialize()) {
            Giga::Diag::LogLine(L"gui-smoke: initialize failed");
            return 2;
        }
        return app.RunGuiSmoke() ? 0 : 1;
    }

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

    // Если в командной строке передан путь к папке — открываем её как корень
    // проекта в File Explorer (чтобы дерево не показывало всегда корень Zero IDE).
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(pCmdLine, &argc);
    if (argv != nullptr) {
        for (int i = 0; i < argc; ++i) {
            std::wstring arg = argv[i];
            if (arg.rfind(L"--", 0) == 0) continue;
            if (::GetFileAttributesW(arg.c_str()) != INVALID_FILE_ATTRIBUTES) {
                DWORD attr = ::GetFileAttributesW(arg.c_str());
                if (attr & FILE_ATTRIBUTE_DIRECTORY) {
                    app.OpenFolder(arg);
                }
            }
        }
        ::LocalFree(argv);
    }

    return app.Run();
}
