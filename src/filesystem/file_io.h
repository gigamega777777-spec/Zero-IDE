// file_io.h — чтение и запись текстовых файлов (UTF-8)

#pragma once

#include <string>
#include <filesystem>
#include <system_error>
#include <cstdint>

namespace Giga::Filesystem {

// Читает файл в std::string (UTF-8).
// Возвращает true при успехе. При ошибке заполняет ec.
bool ReadText(const std::filesystem::path& path,
              std::string& outText,
              std::error_code& ec) noexcept;

// Записывает std::string в файл (UTF-8, перезапись).
// Возвращает true при успехе. При ошибке заполняет ec.
bool WriteText(const std::filesystem::path& path,
               const std::string& text,
               std::error_code& ec) noexcept;

// Проверяет, существует ли путь.
bool Exists(const std::filesystem::path& path) noexcept;

// Возвращает размер файла в байтах, или 0 если файла нет.
std::uintmax_t FileSize(const std::filesystem::path& path) noexcept;

} // namespace Giga::Filesystem
