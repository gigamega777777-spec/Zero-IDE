# Инструкция по сборке Zero IDE (Windows)

## 1. Предварительные требования

| Компонент | Версия | Примечание |
|-----------|--------|------------|
| Windows | 10 / 11 | Целевая платформа (ConPTY — 1809+) |
| MSVC (Visual Studio 2022 или Build Tools) | Любая современная | Компонент "Разработка классических приложений на C++" |
| CMake | 3.15+ | Генератор проектов MSBuild или Ninja |
| Git | Любая | Для build ID (коммит/дата) и подмодулей/исходников |

## 2. Исходники Scintilla и Lexilla

Zero IDE не включает исходники Scintilla и Lexilla прямо в репозиторий (они
кладутся в `third_party/`, см. `.gitignore`). Разместите их:

```cmd
git submodule add https://github.com/scintillaorg/scintilla.git third_party/scintilla
git submodule add https://github.com/scintillaorg/lexilla.git third_party/lexilla
git submodule update --init --recursive
```

Или скопируйте архивы в `third_party/scintilla` и `third_party/lexilla`.
Обязательны:
- `third_party/scintilla/include/Scintilla.h`
- `third_party/lexilla/include/ILexer.h` (или `Lexilla.h`)

## 3. Идентификатор сборки

CMake на этапе конфигурации формирует `build_id`:

```
zeroide-<YYYYMMDD>-<git-sha-12>[-dirty][-ci<run_number>]
```

- дата/коммит — из Git; для не-git сборки — текущая дата и `nogit`;
- `-dirty` — если есть незакоммиченные изменения;
- `-ci<run>` — добавляется в CI (`-DZERO_BUILD_ID_SUFFIX=-ci${{ github.run_number }}`),
  чтобы повторная сборка того же коммита была отличаема.

ID попадает в:
- `build/build_info.txt` и сгенерированный `build/generated/build_id.h`;
- заголовок `ZeroIDE.log`, About, строку состояния;
- имя артефакта `ZeroIDE-windows-x64-<build_id>.zip` и `BUILD_INFO.txt` в архиве.

Локально суффикс можно задать:

```cmd
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release "-DZERO_BUILD_ID_SUFFIX=-mytest"
```

## 4. Настройка и сборка

```cmd
:: Из корня репозитория Zero IDE
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

Готовые файлы:
```
build\Release\ZeroIDE.exe
build\Release\JetBrainsMono-Regular.ttf   (копия для фолбэка/отладки)
build\build_info.txt                      (build_id, commit, дата)
build\generated\build_id.h                (встроенный идентификатор)
```

Шрифт **встроен в exe** как RCDATA (`src/core/fonts.cpp`, `resources/ZeroIDEFont.rc.in`)
и регистрируется через `AddFontMemResourceEx` — отдельный TTF/установка не нужны.
Копия TTF рядом с exe сохранена как фолбэк и для удобства; приложение сначала
использует встроенный ресурс.

Артефакт GitHub Actions (`ZeroIDE-windows-x64-<build_id>.zip`) содержит exe,
TTF (опционально), `BUILD_INFO.txt`, `OFL.txt`, `README_TEST.txt` и `.sha256`.
Распакуйте целиком и запустите `ZeroIDE.exe`; журнал — `ZeroIDE.log` рядом
(или `%TEMP%\ZeroIDE.log`).

Для отладочной сборки замените `Release` на `Debug` (build_id останется
отличимым по суффиксу/конфигурации; при необходимости добавьте свой suffix).

## 5. Запуск

```cmd
build\Release\ZeroIDE.exe
```

Режим smoke-теста (без окна/цикла сообщений, код возврата 0/1/2):

```cmd
build\Release\ZeroIDE.exe --selftest
```

Проверяет шрифт, ConPTY, первый вывод и ввод/вывод (`echo $env:COMPUTERNAME` → вывод имени компьютера; в логе `selftest: markerFound=1`).
В CI exe запускается отдельно, **без TTF рядом**, чтобы проверить встроенный
шрифт; сам CI собирает чистый `build` и прогоняет этот режим.

Дополнительный GUI-смоук (`--gui-smoke`) показывает окно и проверяет:
ровно один `Scintilla` и один `Edit`, постоянную левую панель `SysTreeView32`
с непустым деревом, фокус/клик по дереву и терминалу, открытие файла
двойным кликом в существующем редакторе, ввод/эхо в терминале и отсутствие
перекрытия панелей после ресайза. В CI это отдельный шаг; он использует
синтетические сообщения, поэтому человеческий опыт всё равно нужно
подтвердить на целевой Windows.

## 6. Проверка

После запуска должно открыться окно Zero IDE с меню и строкой состояния
(в ней есть `build <id>`). Терминал и файловый менеджер проверяются по
[TESTING.md](TESTING.md). Журнал: `Help > Open log` (Ctrl+Shift+L),
`ZeroIDE.log` рядом с exe или `%TEMP%\ZeroIDE.log`.
В логе: `font: embedded ... registered`, `pty: CreatePseudoConsole ok`,
`pty: started`, `pty: read`, `pty: write`, `layout(...)`/`children(...)`/`top(...)`.

## 7. Устранение проблем

### Ошибка: `InitializeScintilla` не найден при линковке
Scintilla должна экспортировать `InitializeScintilla(HINSTANCE)`. Если версия
иная: найдите регистрацию класса "Scintilla" в `third_party/scintilla/win32/ScintillaWin.cxx`,
поправьте объявление/вызов в `src/core/application.h`/`application.cpp` или
реализуйте обёртку.

### Ошибка: `STATUSCLASSNAME` не найден
Нужен `<commctrl.h>` и `comctl32.lib` (уже в CMake).

### Ошибка: ресурсы (.rc) не компилируются
Убедитесь, что в Visual Studio установлен компонент компилятора ресурсов
(входит в обычный набор C++). `ZeroIDEFont.rc` генерируется CMake из
`resources/ZeroIDEFont.rc.in`; путь к TTF подставляется абсолютным.

### `font: embedded font resource not found` / `AddFontMemResourceEx failed`
Проверьте, что exe собран из текущего коммита (ресурс шрифта должен быть в RC),
и что лог относится к этой сборке (`build_id`). Фолбэк — TTF рядом с exe.

### `pty: CreatePseudoConsole ... failed hr=... win32=...`
См. строки `os: ...`, типы пайлов (`type=0x3` — pipe) и `CreateProcessW failed`
в логе. ConPTY требует Windows 10 1809+/Server 2019+ и синхронные пайлы
(`CreatePipe`). Код 122 как `win32` может отличаться от HRESULT — в логе есть оба.
Если повод не ясен, пришлите полный текст лога и версию Windows (`os:`).

## 8. Размер и производительность (ориентиры)

- `ZeroIDE.exe` (Release, с встроенным шрифтом): несколько МБ.
- Холодный запуск: < 1 с.
- Рабочий набор в простое: 30–50 МБ.

## 9. Кроссплатформенность (будущее)

Linux-порт планируется через отдельную платформенную подсистему в
`src/platform/linux/`. На данный момент собирается только под Windows.