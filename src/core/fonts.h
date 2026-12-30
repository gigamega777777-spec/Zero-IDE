// fonts.h — регистрация шрифта из памяти и проверка наличия семейства.
#pragma once

#include <windows.h>

#include <cstddef>

namespace Giga::Diag {

// Регистрирует шрифт TrueType из памяти (AddFontMemResourceEx).
// Владение данными остаётся за вызывающим: буфер должен жить, пока шрифт
// зарегистрирован, пока не вызван UnregisterFontMemory.
// При успехе в *outFont (если не nullptr) кладётся дескриптор для
// RemoveFontMemResourceEx. Возвращает false при ошибке.
bool RegisterFontMemory(const void* data, std::size_t size, HANDLE* outFont);

// Снимает регистрацию шрифта из памяти (идемпотентно).
void UnregisterFontMemory(HANDLE font);

// true, если семейство family видно в текущем процессе (например, после
// AddFontMemResourceEx/AddFontResourceEx). Используется для честного лога:
// «шрифт применён» ≠ «семейство действительно зарегистрировано».
bool FontFamilyAvailable(const wchar_t* family);

} // namespace Giga::Diag