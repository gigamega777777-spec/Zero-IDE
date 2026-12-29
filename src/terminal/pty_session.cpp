// pty_session.cpp — реализация ConPTY (Windows 10 1809+).
#include "pty_session.h"

#include <cstdlib>
#include <thread>
#include <vector>

namespace Giga::Terminal {

DWORD WINAPI PtySession::ReaderThread(void* param)
{
    auto* self = static_cast<PtySession*>(param);

    std::vector<char> buf(8192);
    std::string pending; // непреобразованные байты UTF-16LE (0..3)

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
        if (units.empty()) continue;

        std::string utf8(units.size() * 4 + 4, '\0');
        const int need = ::WideCharToMultiByte(CP_UTF8, 0, units.data(), static_cast<int>(units.size()),
                                              utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr);
        if (need <= 0) continue;
        utf8.resize(static_cast<std::size_t>(need));
        if (self->onOutput_) {
            self->onOutput_(utf8.data(), utf8.size());
        }
    }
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
    if (!::CreatePipe(&inR, &inW, nullptr, 0)) return false;
    if (!::CreatePipe(&outR, &outW, nullptr, 0)) {
        ::CloseHandle(inR);
        ::CloseHandle(inW);
        return false;
    }
    // Неиспользуемые концы закрываем в родителе.
    ::CloseHandle(inR);
    ::CloseHandle(outW);

    COORD size{120, 30};
    if (!::CreatePseudoConsole(size, inW, outR, 0, &pc_)) {
        ::CloseHandle(inW);
        ::CloseHandle(outR);
        return false;
    }
    hInW_ = inW;
    hOutR_ = outR;

    // Дочерний процесс не должен наследовать хендлы pipe — они нужны
    // только родителю для связи с псевдоконсолью. Иначе ReadFile может
    // не получить EOF и вывод не доходит до родителя.
    ::SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOEXW si = {};
    // При EXTENDED_STARTUPINFO_PRESENT cb — размер STARTUPINFOEX.
    si.StartupInfo.cb = sizeof(si);

    // Двухступенчатое создание списка атрибутов (сначала размер, потом буфер).
    SIZE_T attrSize = 0;
    if (!::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize)) {
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
        hInW_ = nullptr;
        hOutR_ = nullptr;
        return false;
    }
    LPPROC_THREAD_ATTRIBUTE_LIST attrList = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
        std::malloc(attrSize));
    if (attrList == nullptr) {
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
        hInW_ = nullptr;
        hOutR_ = nullptr;
        return false;
    }
    if (!::InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize)) {
        std::free(attrList);
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
        hInW_ = nullptr;
        hOutR_ = nullptr;
        return false;
    }

    if (!::UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                    pc_, sizeof(HPCON), nullptr, nullptr)) {
        ::DeleteProcThreadAttributeList(attrList);
        std::free(attrList);
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
        hInW_ = nullptr;
        hOutR_ = nullptr;
        return false;
    }
    si.lpAttributeList = attrList;

    std::wstring cmd = cmdLine;
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    PROCESS_INFORMATION pi = {};
    const BOOL ok = ::CreateProcessW(
        exe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
        EXTENDED_STARTUPINFO_PRESENT, nullptr,
        cwd.empty() ? nullptr : cwd.c_str(), &si.StartupInfo, &pi);

    ::DeleteProcThreadAttributeList(attrList);
    std::free(attrList);

    if (!ok) {
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
        hInW_ = nullptr;
        hOutR_ = nullptr;
        return false;
    }
    proc_ = pi.hProcess;

    running_.store(true);
    reader_ = std::thread([this]() { ReaderThread(this); });
    return true;
}

void PtySession::Write(const std::string& data)
{
    if (hInW_ == nullptr || data.empty()) return;

    // В псевдоконсоль ввод передаётся в UTF-16LE.
    const int wlen = ::MultiByteToWideChar(CP_UTF8, 0, data.data(), static_cast<int>(data.size()), nullptr, 0);
    if (wlen <= 0) return;
    std::wstring wide(static_cast<std::size_t>(wlen), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, data.data(), static_cast<int>(data.size()), wide.data(), wlen);

    DWORD written = 0;
    ::WriteFile(hInW_, wide.data(), static_cast<DWORD>(wide.size() * sizeof(wchar_t)), &written, nullptr);
}

void PtySession::Resize(int cols, int rows)
{
    if (pc_ == nullptr) return;
    ::ResizePseudoConsole(pc_, COORD{static_cast<SHORT>(cols), static_cast<SHORT>(rows)});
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

    if (pc_ != nullptr) {
        // Псевдоконсоль владеет pipe-концами: закрываем только её.
        ::ClosePseudoConsole(pc_);
        pc_ = nullptr;
    }
    hInW_ = nullptr;
    hOutR_ = nullptr;
}

} // namespace Giga::Terminal