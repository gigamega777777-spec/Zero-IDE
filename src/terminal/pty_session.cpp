// pty_session.cpp — реализация ConPTY (Windows 10 1809+).
#include "pty_session.h"

#include "core/log.h"

using Giga::Diag::LogLine;

#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace Giga::Terminal {

namespace {

// Короткий представление UTF-8 для журнала: без управляющих символов,
// с ограничением длины. Не используется для вывода, только для лога.
std::wstring PreviewUtf8(const std::string& utf8, int maxChars)
{
    if (utf8.empty()) {
        return L"";
    }
    int wlen = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                    nullptr, 0);
    if (wlen <= 0) {
        return L"";
    }
    std::wstring wide(static_cast<std::size_t>(wlen), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                          wide.data(), wlen);

    std::wstring out;
    out.reserve(wide.size());
    for (wchar_t ch : wide) {
        if (static_cast<int>(out.size()) >= maxChars) {
            out += L"…";
            break;
        }
        if (ch == L'\n' || ch == L'\r' || ch == L'\t') {
            out.push_back(ch);
        } else if (ch < 0x20 || ch == 0x7F) {
            out.push_back(L'.');
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

void ClosePipeHandle(HANDLE& h)
{
    if (h != nullptr) {
        ::CloseHandle(h);
        h = nullptr;
    }
}

struct OsVersionInfo {
    DWORD dwOSVersionInfoSize = 0;
    DWORD dwMajorVersion = 0;
    DWORD dwMinorVersion = 0;
    DWORD dwBuildNumber = 0;
    DWORD dwPlatformId = 0;
    wchar_t szCSDVersion[128] = {};
};

using RtlGetVersionFn = HRESULT (WINAPI*)(OSVERSIONINFOW*);

void LogOsInfoOnce()
{
    static bool logged = false;
    if (logged) {
        return;
    }
    logged = true;

    HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (ntdll != nullptr) {
        const auto fn = reinterpret_cast<RtlGetVersionFn>(
            ::GetProcAddress(ntdll, "RtlGetVersion"));
        OsVersionInfo vi{};
        vi.dwOSVersionInfoSize = sizeof(vi);
        if (fn != nullptr && fn(reinterpret_cast<OSVERSIONINFOW*>(&vi)) == S_OK) {
            LogLine(L"os: version=%lu.%lu build=%lu platform=%lu csd=%s",
                    static_cast<unsigned long>(vi.dwMajorVersion),
                    static_cast<unsigned long>(vi.dwMinorVersion),
                    static_cast<unsigned long>(vi.dwBuildNumber),
                    static_cast<unsigned long>(vi.dwPlatformId),
                    vi.szCSDVersion);
            return;
        }
    }

    OSVERSIONINFOEXW vi = {};
    vi.dwOSVersionInfoSize = sizeof(vi);
    if (::GetVersionExW(reinterpret_cast<OSVERSIONINFOW*>(&vi))) {
        LogLine(L"os: version=%lu.%lu build=%lu (GetVersionEx)",
                static_cast<unsigned long>(vi.dwMajorVersion),
                static_cast<unsigned long>(vi.dwMinorVersion),
                static_cast<unsigned long>(vi.dwBuildNumber));
    }
}

void LogPipeHandle(const wchar_t* name, HANDLE handle)
{
    if (handle == nullptr) {
        LogLine(L"pty: %s=null", name);
        return;
    }
    LogLine(L"pty: %s=%llu type=%lu",
            name,
            static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(handle)),
            static_cast<unsigned long>(::GetFileType(handle)));
}

} // namespace

DWORD WINAPI PtySession::ReaderThread(void* param)
{
    auto* self = static_cast<PtySession*>(param);

    std::vector<char> buf(8192);
    int logged = 0;

    while (self->running_.load()) {
        DWORD read = 0;
        if (!::ReadFile(self->hOutR_, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr) || read == 0) {
            break;
        }

        // Поток ConPTY — UTF-8 (plain text + VT sequences). Передаём байты
        // как есть: TerminalView докачает неполные кодюинты между кусками.
        if (logged < 50) {
            ++logged;
            const std::string preview(buf.data(), read);
            if (logged <= 3) {
                LogLine(L"pty: read %lu bytes preview=%s", read, PreviewUtf8(preview, 200).c_str());
            } else {
                LogLine(L"pty: read %lu bytes", read);
            }
        }

        if (self->onOutput_) {
            self->onOutput_(buf.data(), read);
        }
    }

    LogLine(L"pty: reader stopped (logged=%d)", logged);
    return 0;
}

PtySession::~PtySession()
{
    Stop();
}

bool PtySession::Start(const std::wstring& exe, const std::wstring& cmdLine,
                      const std::wstring& cwd, OutputHandler onOutput)
{
    Stop();
    onOutput_ = std::move(onOutput);
    LogOsInfoOnce();

    COORD size{120, 30};
    HPCON pc = nullptr;
    HANDLE inR = nullptr, inW = nullptr;
    HANDLE outR = nullptr, outW = nullptr;
    bool created = false;
    HRESULT lastHr = E_FAIL;
    DWORD lastWin32 = 0;

    // Одна повторная попытка: снимаем возможные гонки/дефицит ресурсов.
    for (int attempt = 1; attempt <= 2 && !created; ++attempt) {
        inR = inW = outR = outW = nullptr;
        pc = nullptr;

        if (!::CreatePipe(&inR, &inW, nullptr, 0)) {
            LogLine(L"pty: CreatePipe(input) attempt %d failed: %lu", attempt, ::GetLastError());
            continue;
        }
        if (!::CreatePipe(&outR, &outW, nullptr, 0)) {
            LogLine(L"pty: CreatePipe(output) attempt %d failed: %lu", attempt, ::GetLastError());
            ::CloseHandle(inR);
            ::CloseHandle(inW);
            inR = inW = nullptr;
            continue;
        }

        LogPipeHandle(L"inR (pseudo input)", inR);
        LogPipeHandle(L"inW (app input)", inW);
        LogPipeHandle(L"outR (app output)", outR);
        LogPipeHandle(L"outW (pseudo output)", outW);

        // Концы пайлов:
        //   вход:  inR — чтение (псевдоконсоль), inW — запись (приложение);
        //   выход: outR — чтение (приложение), outW — запись (псевдоконсоль).
        // CreatePseudoConsole получает конец ЧТЕНИЯ входа и конец ЗАПИСИ выхода.
        const HRESULT hr = ::CreatePseudoConsole(size, inR, outW, 0, &pc);
        if (SUCCEEDED(hr) && pc != nullptr) {
            created = true;
            LogLine(L"pty: CreatePseudoConsole ok hr=0x%08X attempt=%d size=%ux%u",
                    static_cast<unsigned int>(hr), attempt,
                    static_cast<unsigned>(size.X), static_cast<unsigned>(size.Y));
            break;
        }

        lastHr = hr;
        lastWin32 = ::GetLastError();
        LogLine(L"pty: CreatePseudoConsole attempt %d failed hr=0x%08X win32=%lu size=%ux%u",
                attempt, static_cast<unsigned int>(hr),
                static_cast<unsigned long>(lastWin32),
                static_cast<unsigned>(size.X), static_cast<unsigned>(size.Y));

        ::CloseHandle(inR);
        ::CloseHandle(inW);
        ::CloseHandle(outR);
        ::CloseHandle(outW);
        inR = inW = outR = outW = nullptr;
        pc = nullptr;
    }

    if (!created) {
        LogLine(L"pty: giving up after CreatePseudoConsole attempts (last hr=0x%08X win32=%lu)",
                static_cast<unsigned int>(lastHr), static_cast<unsigned long>(lastWin32));
        return false;
    }

    hInR_ = inR;
    hOutW_ = outW;
    hInW_ = inW;
    hOutR_ = outR;
    pc_ = pc;

    // Оставляем дефолтное поведение CreatePipe: хэндлы пайлов не
    // наследуются дочерним процессом (bInheritHandles=FALSE); связь с
    // псевдоконсолью идёт через PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE.

    STARTUPINFOEXW si = {};
    // При EXTENDED_STARTUPINFO_PRESENT cb — размер STARTUPINFOEX.
    si.StartupInfo.cb = sizeof(si);

    // Двухступенчатое создание списка атрибутов: первый вызов с NULL
    // возвращает FALSE/ERROR_INSUFFICIENT_BUFFER (122) и требуемый размер —
    // это норма, а не ошибка. Вторая инициализация с буфером должна успешно
    // завершиться.
    SIZE_T attrSize = 0;
    if (!::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize) &&
        ::GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        LogLine(L"pty: InitializeProcThreadAttributeList(size) failed: %lu", ::GetLastError());
        CleanupHandles();
        return false;
    }
    if (attrSize == 0) {
        LogLine(L"pty: InitializeProcThreadAttributeList size is 0");
        CleanupHandles();
        return false;
    }
    LPPROC_THREAD_ATTRIBUTE_LIST attrList = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
        std::malloc(attrSize));
    if (attrList == nullptr) {
        LogLine(L"pty: malloc(attrList) failed");
        CleanupHandles();
        return false;
    }
    if (!::InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize)) {
        LogLine(L"pty: InitializeProcThreadAttributeList failed: %lu", ::GetLastError());
        std::free(attrList);
        CleanupHandles();
        return false;
    }

    if (!::UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                    pc_, sizeof(HPCON), nullptr, nullptr)) {
        LogLine(L"pty: UpdateProcThreadAttribute failed: %lu", ::GetLastError());
        ::DeleteProcThreadAttributeList(attrList);
        std::free(attrList);
        CleanupHandles();
        return false;
    }
    si.lpAttributeList = attrList;

    std::wstring cmd = cmdLine;
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    PROCESS_INFORMATION pi = {};
    const BOOL processCreated = ::CreateProcessW(
        exe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
        EXTENDED_STARTUPINFO_PRESENT, nullptr,
        cwd.empty() ? nullptr : cwd.c_str(), &si.StartupInfo, &pi);

    ::DeleteProcThreadAttributeList(attrList);
    std::free(attrList);

    if (!processCreated) {
        LogLine(L"pty: CreateProcessW failed: %lu", ::GetLastError());
        CleanupHandles();
        return false;
    }

    proc_ = pi.hProcess;
    ::CloseHandle(pi.hThread);

    // ConPTY: хэндлы, переданные в CreatePseudoConsole, после успешного
    // CreateProcess закрываются в хосте. Закрываем и копии здесь — иначе
    // выходной pipe останется открыт (наша копия outW) и ReadFile не
    // получит EOF, когда дочерний процесс завершится.
    if (hInR_ != nullptr) {
        ::CloseHandle(hInR_);
        hInR_ = nullptr;
    }
    if (hOutW_ != nullptr) {
        ::CloseHandle(hOutW_);
        hOutW_ = nullptr;
    }

    running_.store(true);
    reader_ = std::thread([this]() { ReaderThread(this); });
    LogLine(L"pty: started pid=%llu (pc-side pipe ends closed)",
            static_cast<unsigned long long>(pi.dwProcessId));
    return true;
}

void PtySession::Write(const std::string& data)
{
    if (hInW_ == nullptr || data.empty()) {
        return;
    }

    static int logged = 0;
    if (logged < 20) {
        ++logged;
        LogLine(L"pty: write %lu bytes preview=%s", static_cast<unsigned long>(data.size()),
                PreviewUtf8(data, 80).c_str());
    }

    // Ввод в псевдоконсоль — UTF-8 (text/VT), как и выход.
    DWORD written = 0;
    if (!::WriteFile(hInW_, data.data(), static_cast<DWORD>(data.size()), &written, nullptr)) {
        LogLine(L"pty: WriteFile failed: %lu (sent %lu of %lu)",
                ::GetLastError(), static_cast<unsigned long>(written),
                static_cast<unsigned long>(data.size()));
    }
}

void PtySession::Resize(int cols, int rows)
{
    if (pc_ == nullptr) return;
    ::ResizePseudoConsole(pc_, COORD{static_cast<SHORT>(cols), static_cast<SHORT>(rows)});
}

void PtySession::CleanupHandles()
{
    if (pc_ != nullptr) {
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
    }
    ClosePipeHandle(hInW_);
    ClosePipeHandle(hOutR_);
    ClosePipeHandle(hInR_);
    ClosePipeHandle(hOutW_);
}

void PtySession::Stop()
{
    running_.store(false);

    if (proc_ != nullptr) {
        ::TerminateProcess(proc_, 0);
        ::CloseHandle(proc_);
        proc_ = nullptr;
    }

    if (reader_.joinable()) {
        // Снимаем блокировку с ReadFile, чтобы join не подвис на выходе.
        ::CancelSynchronousIo(reader_.native_handle());
        reader_.join();
    }

    CleanupHandles();
}

} // namespace Giga::Terminal
