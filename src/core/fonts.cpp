// fonts.cpp — регистрация JetBrains Mono из встроенного ресурса (TTF в памяти).
#include "fonts.h"

#include <string.h>
#include <wchar.h>

// В этом SDK-компоновке функция не объявлена в windows.h; сигнатура
// документирована и стабильна, дублирующее объявление безопасно.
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

    // Документированная сигнатура: (pb, cb, lpszNames) — 3 аргумента.
    const HANDLE font = ::AddFontMemResourceExW(data, static_cast<DWORD>(size), nullptr);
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

    // Не перечисляем шрифты (там легко попасться сигнатуры колбэков/семейства),
    // а создаём шрифт и смотрим, какой гарнитура реально выбран в контексте.
    HDC dc = ::CreateCompatibleDC(nullptr);
    if (dc == nullptr) {
        return false;
    }

    bool found = false;
    HFONT font = ::CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, FIXED_PITCH, family);
    if (font != nullptr) {
        ::SelectObject(dc, font);
        wchar_t face[64] = {};
        if (::GetTextFaceW(dc, 64, face) > 0 && ::lstrcmpiW(face, family) == 0) {
            found = true;
        }
        ::DeleteObject(font);
    }
    ::DeleteDC(dc);
    return found;
}

} // namespace Giga::Diag