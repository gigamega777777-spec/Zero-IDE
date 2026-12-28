// file_io.cpp — реализация чтения/записи файлов (Windows)

#include "file_io.h"

#include <fstream>
#include <windows.h>

namespace Giga::Filesystem {

bool ReadText(const std::filesystem::path& path,
              std::string& outText,
              std::error_code& ec) noexcept
{
    ec.clear();

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        ec.assign(static_cast<int>(GetLastError()), std::system_category());
        return false;
    }

    auto size = file.tellg();
    if (size < 0) {
        ec.assign(static_cast<int>(GetLastError()), std::system_category());
        return false;
    }

    file.seekg(0, std::ios::beg);

    outText.resize(static_cast<std::size_t>(size));
    if (size > 0) {
        file.read(outText.data(), size);
    }

    if (!file) {
        ec.assign(static_cast<int>(GetLastError()), std::system_category());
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
        ec.assign(static_cast<int>(GetLastError()), std::system_category());
        return false;
    }

    file.write(text.data(), static_cast<std::streamsize>(text.size()));

    if (!file) {
        ec.assign(static_cast<int>(GetLastError()), std::system_category());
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
