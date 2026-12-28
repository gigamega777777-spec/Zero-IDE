// file_io.cpp — реализация чтения/записи файлов (Windows)

#include "file_io.h"

#include <cerrno>
#include <cstring>
#include <fstream>
#include <system_error>

namespace Giga::Filesystem {

namespace {

// std::ifstream / std::ofstream не устанавливают Win32 GetLastError().
// Используем errno / системную категорию для понятного кода ошибки.
std::error_code makeFileError() noexcept
{
    return std::error_code(errno, std::generic_category());
}

} // namespace

bool ReadText(const std::filesystem::path& path,
              std::string& outText,
              std::error_code& ec) noexcept
{
    ec.clear();

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        ec = makeFileError();
        return false;
    }

    auto size = file.tellg();
    if (size < 0) {
        ec = makeFileError();
        return false;
    }

    file.seekg(0, std::ios::beg);

    outText.resize(static_cast<std::size_t>(size));
    if (size > 0) {
        file.read(outText.data(), size);
    }

    if (!file) {
        ec = makeFileError();
        return false;
    }

    return true;
}

bool WriteText(const std::filesystem::path& path,
               const std::string& text,
               std::error_code& ec) noexcept
{
    ec.clear();

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        ec = makeFileError();
        return false;
    }

    file.write(text.data(), static_cast<std::streamsize>(text.size()));

    if (!file) {
        ec = makeFileError();
        return false;
    }

    return true;
}

bool Exists(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

std::uintmax_t FileSize(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return 0;
    }
    return size;
}

} // namespace Giga::Filesystem
