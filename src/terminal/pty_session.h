// pty_session.h — сессия псевдоконсолі (ConPTY) для вложенного терминала.
#pragma once

#include <windows.h>

#include <cstddef>
#include <functional>
#include <string>
#include <thread>

namespace Giga::Terminal {

// Управляет дочерним процессом (shell) через ConPTY.
// Вывод читается в отдельном потоке и передаётся в callback (сырые байты).
// Ввод — через Write(). Размер — через Resize().
class PtySession {
public:
    using OutputHandler = std::function<void(const char* data, std::size_t size)>;

    PtySession() = default;
    ~PtySession();

    PtySession(const PtySession&) = delete;
    PtySession& operator=(const PtySession&) = delete;

    // Запускает shell. exe/cmdLine — команда; cwd — рабочая папка.
    bool Start(const std::wstring& exe, const std::wstring& cmdLine,
              const std::wstring& cwd, OutputHandler onOutput);
    void Write(const std::string& data); // байты во ввод дочернего процесса
    void Resize(int cols, int rows);
    void Stop();

    bool IsRunning() const noexcept { return running_; }

private:
    static DWORD WINAPI ReaderThread(void* param);

    HANDLE hInW_ = nullptr;    // запись в stdin дочернего процесса
    HANDLE hOutR_ = nullptr;   // чтение stdout дочернего процесса
    HPCON pc_ = nullptr;
    HANDLE proc_ = nullptr;
    std::thread reader_;
    OutputHandler onOutput_;
    bool running_ = false;
    std::wstring cwd_;
};

} // namespace Giga::Terminal
