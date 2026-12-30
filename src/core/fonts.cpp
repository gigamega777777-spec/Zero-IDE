// fonts.cpp — проверка наличия семейства шрифта в текущем процессе.
#include "fonts.h"

#include <string.h>
#include <wchar.h>

namespace Giga::Diag {

bool FontFamilyAvailable(const wchar_t* family)
{
    if (family == nullptr) {
        return false;
    }

    // Не перечисляем шрифты (там легко попасться сигнатуры колбэков/семейства),
    // а создаём шрифт и смотрим, какой гарнитура реально выбрана в контексте.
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