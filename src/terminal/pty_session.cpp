// pty_session.cpp — реализация ConPTY (Windows 10 1809+).
#include "pty_session.h"

#include <thread>
#include <vector>

namespace Giga::Terminal {

namespace {

// Читаем из pipe до закрытия/ошибки.
void ReadLoop(HANDLE hRead, PtySession* self)
{
    std::vector<char> buf(8192);
    while (self->running_) {
        DWORD read = 0;
        if (!::ReadFile(hRead, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr) || read == 0) {
            break;
        }
        if (self->onOutput_) {
            self->onOutput_(buf.data(), read);
        }
    }
}

} // namespace

PtySession::~PtySession()
{
    Stop();
}

bool PtySession::Start(const std::wstring& exe, const std::wstring& cmdLine,
                      const std::wstring& cwd, OutputHandler onOutput)
{
    Stop();
    onOutput_ = std::move(onOutput);

    // Два канала: stdin (пишем во входной) и stdout (читаем из выходного).
    HANDLE inR = nullptr, inW = nullptr;
    HANDLE outR = nullptr, outW = nullptr;
    if (!::CreatePipe(&inR, &inW, nullptr, 0, TRUE)) return false;
    if (!::CreatePipe(&outR, &outW, nullptr, 0, TRUE)) {
        ::CloseHandle(inR); ::CloseHandle(inW);
        return false;
    }
    // Наследуемые концы: дочерний процесс получает их через псевдоконсоль.
    // Закрываем в родителе неиспользуемые концы.
    ::CloseHandle(inR);
    ::CloseHandle(outW);

    COORD size{120, 30};
    if (!::CreatePseudoConsole(size, inW, outR, INVALID_HANDLE_VALUE, &pc_)) {
        ::CloseHandle(inW);
        ::CloseHandle(outR);
        return false;
    }
    hInW_ = inW;
    hOutR_ = outR;

    STARTUPINFOEXW si = {};
    si.StartupInfo.cb = sizeof(si);
    LPPROC_THREAD_ATTRIBUTE_LIST attrList = nullptr;
    if (!::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrList)) {
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
        ::CloseHandle(hInW_); hInW_ = nullptr;
        ::CloseHandle(hOutR_); hOutR_ = nullptr;
        return false;
    }
    if (!::UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                    pc_, sizeof(HCON), nullptr, nullptr)) {
        ::DeleteProcThreadAttributeList(attrList);
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
        ::CloseHandle(hInW_); hInW_ = nullptr;
        ::CloseHandle(hOutR_); hOutR_ = nullptr;
        return false;
    }
    si.lpAttributeList = attrList;

    std::wstring cmd = cmdLine;
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    PROCESS_INFORMATION pi = {};
    BOOL ok = ::CreateProcessW(
        exe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
        EXTENDED_STARTUPINFO_PRESENT, nullptr,
        cwd.empty() ? nullptr : cwd.c_str(), &si.StartupInfo, &pi);

    ::DeleteProcThreadAttributeList(attrList);

    if (!ok) {
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
        ::CloseHandle(hInW_); hInW_ = nullptr;
        ::CloseHandle(hOutR_); hOutR_ = nullptr;
        return false;
    }
    proc_ = pi.hProcess;

    running_ = true;
    reader_ = std::thread([this]() { ReaderThread(this); });
    return true;
}

void PtySession::Write(const std::string& data)
{
    if (hInW_ == nullptr) return;
    DWORD written = 0;
    ::WriteFile(hInW_, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
}

void PtySession::Resize(int cols, int rows)
{
    if (pc_ == nullptr) return;
    ::ResizePseudoConsole(pc_, COORD{static_cast<SHORT>(cols), static_cast<SHORT>(rows)});
}

void PtySession::Stop()
{
    running_ = false;
    if (proc_ != nullptr) {
        ::TerminateProcess(proc_, 0);
        ::CloseHandle(proc_);
        proc_ = nullptr;
    }
    // Закрываем хэндлы, чтобы заблокированный ReadFile разблокировался.
    if (hOutR_ != nullptr) { ::CloseHandle(hOutR_); hOutR_ = nullptr; }
    if (hInW_ != nullptr) { ::CloseHandle(hInW_); hInW_ = nullptr; }
    if (pc_ != nullptr) {
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
    }
    if (reader_.joinable()) reader_.join();
}

DWORD WINAPI PtySession::ReaderThread(void* param)
{
    auto* self = static_cast<PtySession*>(param);
    ReadLoop(self->hOutR_, self);
    return 0;
}

} // namespace Giga::Terminal
