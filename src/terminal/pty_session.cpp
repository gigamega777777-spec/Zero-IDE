// pty_session.cpp — реализация ConPTY (Windows 10 1809+).
#include "pty_session.h"

#include "core/log.h"

using Giga::Diag::LogLine;

#include <cstdlib>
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

} // namespace

DWORD WINAPI PtySession::ReaderThread(void* param)
{
    auto* self = static_cast<PtySession*>(param);

    std::vector<char> buf(8192);
    std::string pending; // непреобразованные байты UTF-16LE (0..3)
    int logged = 0;

    while (self->running_.load()) {
        DWORD read = 0;
        if (!::ReadFile(self->hOutR_, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr) || read == 0) {
            break;
        }
        pending.append(buf.data(), read);

        // Конвертируем UTF-16LE (поток псевдоконсоли) в UTF-8,
        // обрабатывая суррогатные пары и неполный хвостовой кодюинт.
        std::vector<wchar_t> units;
        units.reserve(read / 2 + 1);
        std::size_t i = 0;
        while (i + 1 < pending.size()) {
            wchar_t wc = static_cast<wchar_t>(
                static_cast<unsigned short>(static_cast<unsigned char>(pending[i])) |
                (static_cast<wchar_t>(static_cast<unsigned short>(static_cast<unsigned char>(pending[i + 1]))) << 8));
            i += 2;

            if (wc >= 0xD800 && wc <= 0xDBFF) {
                if (i + 1 < pending.size()) {
                    wchar_t lo = static_cast<wchar_t>(
                        static_cast<unsigned short>(static_cast<unsigned char>(pending[i])) |
                        (static_cast<wchar_t>(static_cast<unsigned short>(static_cast<unsigned char>(pending[i + 1]))) << 8));
                    i += 2;
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        wc = static_cast<wchar_t>(0x10000 + ((wc - 0xD800) << 10) + (lo - 0xDC00));
                    } else {
                        units.push_back(wc);
                        units.push_back(lo);
                        continue;
                    }
                } else {
                    // High surrogate в конце потока — ждём продолжение.
                    i -= 2;
                    break;
                }
            }
            units.push_back(wc);
        }
        pending.erase(0, i);
        if (units.empty()) {
            continue;
        }

        std::string utf8(units.size() * 4 + 4, '\0');
        const int need = ::WideCharToMultiByte(CP_UTF8, 0, units.data(), static_cast<int>(units.size()),
                                              utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr);
        if (need <= 0) {
            continue;
        }
        utf8.resize(static_cast<std::size_t>(need));

        if (logged < 50) {
            ++logged;
            if (logged <= 3) {
                LogLine(L"pty: read %lu bytes preview=%s", read, PreviewUtf8(utf8, 200).c_str());
            } else {
                LogLine(L"pty: read %lu bytes", read);
            }
        }

        if (self->onOutput_) {
            self->onOutput_(utf8.data(), utf8.size());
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

    HANDLE inR = nullptr, inW = nullptr;
    HANDLE outR = nullptr, outW = nullptr;
    if (!::CreatePipe(&inR, &inW, nullptr, 0)) {
        LogLine(L"pty: CreatePipe(input) failed: %lu", ::GetLastError());
        return false;
    }
    if (!::CreatePipe(&outR, &outW, nullptr, 0)) {
        LogLine(L"pty: CreatePipe(output) failed: %lu", ::GetLastError());
        ::CloseHandle(inR);
        ::CloseHandle(inW);
        return false;
    }

    // Концы пайлов:
    //   вход:  inR — чтение (псевдоконсоль), inW — запись (приложение);
    //   выход: outR — чтение (приложение), outW — запись (псевдоконсоль).
    // CreatePseudoConsole получает конец ЧТЕНИЯ входа и конец ЗАПИСИ выхода.
    COORD size{120, 30};
    if (!::CreatePseudoConsole(size, inR, outW, 0, &pc_)) {
        LogLine(L"pty: CreatePseudoConsole failed: %lu", ::GetLastError());
        ::CloseHandle(inR);
        ::CloseHandle(inW);
        ::CloseHandle(outR);
        ::CloseHandle(outW);
        return false;
    }

    hInR_ = inR;
    hOutW_ = outW;
    hInW_ = inW;
    hOutR_ = outR;

    // Дочерний процесс не должен наследовать pipe-хэндлы: они нужны
    // псевдоконсоли/приложению, а не дочернему процессу.
    ::SetHandleInformation(inR, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(outW, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOEXW si = {};
    // При EXTENDED_STARTUPINFO_PRESENT cb — размер STARTUPINFOEX.
    si.StartupInfo.cb = sizeof(si);

    // Двухступенчатое создание списка атрибутов (сначала размер, потом буфер).
    SIZE_T attrSize = 0;
    if (!::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize)) {
        LogLine(L"pty: InitializeProcThreadAttributeList(size) failed: %lu", ::GetLastError());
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
    const BOOL created = ::CreateProcessW(
        exe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
        EXTENDED_STARTUPINFO_PRESENT, nullptr,
        cwd.empty() ? nullptr : cwd.c_str(), &si.StartupInfo, &pi);

    ::DeleteProcThreadAttributeList(attrList);
    std::free(attrList);

    if (!created) {
        LogLine(L"pty: CreateProcessW failed: %lu", ::GetLastError());
        CleanupHandles();
        return false;
    }

    proc_ = pi.hProcess;
    ::CloseHandle(pi.hThread);

    running_.store(true);
    reader_ = std::thread([this]() { ReaderThread(this); });
    LogLine(L"pty: started pid=%llu", static_cast<unsigned long long>(pi.dwProcessId));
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

    // В псевдоконсоль ввод передаётся в UTF-16LE.
    const int wlen = ::MultiByteToWideChar(CP_UTF8, 0, data.data(), static_cast<int>(data.size()), nullptr, 0);
    if (wlen <= 0) return;
    std::wstring wide(static_cast<std::size_t>(wlen), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, data.data(), static_cast<int>(data.size()), wide.data(), wlen);

    DWORD written = 0;
    if (!::WriteFile(hInW_, wide.data(), static_cast<DWORD>(wide.size() * sizeof(wchar_t)), &written, nullptr)) {
        LogLine(L"pty: WriteFile failed: %lu", ::GetLastError());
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
