// fonts.cpp — регистрация JetBrains Mono из встроенного ресурса (TTF в памяти).
#include "fonts.h"

#include <cwchar>
#include <string.h>

// В ряде SDK-компоновках эти два API не объявлены в windows.h; сигнатуры
// документированы и стабильны, дублирующее объявление безопасно.
extern "C" WINBASEAPI HANDLE WINAPI AddFontMemResourceExW(const void* pb, DWORD cb, LPCWSTR lpszNames);
extern "C" WINBASEAPI BOOL WINAPI RemoveFontMemResourceEx(HANDLE h);

namespace Giga::Diag {

namespace {

bool AddFontMemory(const void* data, std::size_t size, HANDLE* outFont)
{
    if (data == nullptr || size == 0 || size > 0xFFFFFFFFu) {
        if (outFont != nullptr) {
            *outFont = nullptr;
        }
        return false;
    }

    const HANDLE font = ::AddFontMemResourceExW(data, static_cast<DWORD>(size), nullptr, nullptr);
    if (font == nullptr) {
        if (outFont != nullptr) {
            *outFont = nullptr;
        }
        return false;
    }
    if (outFont != nullptr) {
        *outFont = font;
    }
    return true;
}

struct FontFamilyContext {
    const wchar_t* family;
    bool found;
};

int CALLBACK EnumFontFamilyProc(LPLOGFONTW logFont, LPWDSTR /*txt*/, LPARAM lParam, DWORD_PTR)
{
    auto* ctx = reinterpret_cast<FontFamilyContext*>(lParam);
    if (logFont != nullptr && logFont->lfFaceName != nullptr &&
        ::CompareStringOrdinal(logFont->lfFaceName, -1, ctx->family, -1, TRUE) == CSTR_EQUAL) {
        ctx->found = true;
        return 0; // остановить перечисление
    }
    return 1;
}

} // namespace

bool RegisterFontMemory(const void* data, std::size_t size, HANDLE* outFont)
{
    return AddFontMemory(data, size, outFont);
}

void UnregisterFontMemory(HANDLE font)
{
    if (font != nullptr) {
        ::RemoveFontMemResourceEx(font);
    }
}

bool FontFamilyAvailable(const wchar_t* family)
{
    if (family == nullptr) {
        return false;
    }

    FontFamilyContext context{family, false};
    ::EnumFontFamiliesExW(nullptr, nullptr, &EnumFontFamilyProc,
                          reinterpret_cast<LPARAM>(&context), 0);
    return context.found;
}

} // namespace Giga::Diag