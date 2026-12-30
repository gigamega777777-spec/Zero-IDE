// fonts.h — проверка наличия семейства шрифта в текущем процессе.
#pragma once

#include <windows.h>

namespace Giga::Diag {

// true, если семейство family видно в текущем процессе (например, после
// AddFontResourceEx/AddFontMemResourceEx). Используется для честного лога:
// «шрифт зарегистрирован» ≠ «семейство действительно выбрано в DC».
bool FontFamilyAvailable(const wchar_t* family);

} // namespace Giga::Diag