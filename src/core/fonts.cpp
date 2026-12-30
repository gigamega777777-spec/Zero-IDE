// fonts.cpp — регистрация JetBrains Mono из встроенного ресурса (TTF в памяти).
#include "fonts.h"

#include <cwchar>
#include <string.h>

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

int CALLBACK EnumFontFamilyProc(LPLOGFONTW logFont, LPSTR /*txt*/, LPARAM /*lParam*/, DWORD_PTR)
{
    auto* ctx = reinterpret_cast<FontFamilyContext*>(lParam);
    if (logFont != nullptr && logFont->lfFaceName != nullptr &&
        _wcsicmp(logFont->lfFaceName, ctx->family) == 0) {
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