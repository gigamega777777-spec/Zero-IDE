# Zero IDE

Минималистичная, высокопроизводительная среда разработки для компьютеров с ограниченными ресурсами.

**Цель:** максимальная производительность, минимальное потребление оперативной памяти, только необходимые функции.

## Технологический стек (MVP)

| Компонент | Технология |
|-----------|------------|
| Язык | C++17 |
| Сборка | CMake 3.15+, MSVC (Windows) |
| Интерфейс | Win32 API (нативные окна, меню, диалоги) |
| Редактор | Scintilla + Lexilla (статические библиотеки) |
| Терминал | ConPTY + EDIT (UTF-8, PowerShell) |
| Файловые операции | Win32 API, C++17 filesystem |
| Строка состояния | Windows Common Controls (comctl32) |

## Структура репозитория

```
ZeroIDE/
├── CMakeLists.txt          # Конфигурация сборки, build_id, встроенный шрифт
├── README.md               # Этот файл
├── docs/
│   ├── ARCHITECTURE.md     # Архитектура MVP
│   ├── BUILD.md            # Инструкции сборки/версионирования
│   ├── TESTING.md          # Критерии, чек-лист, чтение лога
│   └── ROADMAP.md          # План развития
├── src/
│   ├── main.cpp            # WinMain точка входа (+ --selftest)
│   ├── core/
│   │   ├── application.h   # Класс Application (главное окно, цикл, панели)
│   │   ├── application.cpp
│   │   ├── log.h           # Журнал, build_id, top/children, OS info
│   │   ├── fonts.h/.cpp    # Регистрация шрифта из памяти (AddFontMemResourceEx)
│   ├── editor/
│   │   ├── editor_view.h   # Обёртка над Scintilla (открытие/сохранение, подсветка)
│   │   └── editor_view.cpp
│   ├── filesystem/
│   │   ├── file_io.h       # Чтение/запись файлов (UTF-8)
│   │   └── file_io.cpp
│   └── terminal/
│       ├── pty_session.h/.cpp    # ConPTY (UTF-8, pipes, HRESULT-лог)
│       └── terminal_view.h/.cpp  # EDIT + ConPTY, watchdog, транскрипт
├── resources/
│   ├── ZeroIDE.rc          # Меню, акселераторы
│   ├── ZeroIDEFont.rc.in   # Шаблон встроенного шрифта (генерирует CMake)
│   ├── resource.h          # Идентификаторы ресурсов
│   └── fonts/
│       ├── JetBrainsMono-Regular.ttf  # Шрифт (OFL), встраивается в exe
│       └── OFL.txt                   # Лицензия шрифта
└── third_party/
    ├── scintilla/          # Исходники Scintilla (разместить/скачать)
    └── lexilla/            # Исходники Lexilla (разместить/скачать)
```

## Сборка на Windows

### Предварительные требования

1. **Visual Studio 2022** (или Build Tools) с компонентом "Разработка классических приложений на C++".
2. **CMake 3.15 или новее**, **Git**.
3. **Scintilla** и **Lexilla** — исходники в `third_party/scintilla` и `third_party/lexilla`
   (или скачанные/скопированные архивы; см. `docs/BUILD.md`).

### Пошаговая сборка

```cmd
:: 1. Исходники Scintilla и Lexilla (если ещё не положены в third_party/)
:: скопируйте их в third_party/scintilla и third_party/lexilla

:: 2. Настраиваем CMake (build_id формируется из даты/коммита)
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release

:: 3. Собираем
cmake --build build --config Release

:: 4. Готовые файлы:
:: build\Release\ZeroIDE.exe
:: build\Release\JetBrainsMono-Regular.ttf   (копия/фолбэк; шрифт уже встроен в exe)
:: build\build_info.txt                       (build_id, commit, дата)
:: build\generated\build_id.h                 (встроенный идентификатор)
```

`build_id` вида `zeroide-<YYYYMMDD>-<sha>[-dirty][-ci<run>]` попадает в журнал,
About, строку состояния, `build_info.txt` и имя артефакта. Для локальной
сборки можно добавить пометку:

```cmd
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release "-DZERO_BUILD_ID_SUFFIX=-mytest"
```

Также можно использовать Ninja:

```cmd
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### Встроенный шрифт

JetBrains Mono встраивается в exe как `RCDATA` (CMake генерирует
`build/ZeroIDEFont.rc` из `resources/ZeroIDEFont.rc.in`) и регистрируется
через `AddFontMemResourceEx` (`src/core/fonts.cpp`). Поэтому `ZeroIDE.exe`
работает без `JetBrainsMono-Regular.ttf` рядом; копия TTF сохраняется
как фолбэк/для установки. Лицензия — SIL OFL 1.1 (`resources/fonts/OFL.txt`).

### Готовый артефакт (независимые/версионированные сборки)

GitHub Actions собирает **новый артефакт на каждый запуск** с уникальным именем:

```
ZeroIDE-windows-x64-<build_id>.zip
ZeroIDE-windows-x64-<build_id>.zip.sha256
```

В архиве: `ZeroIDE.exe`, `JetBrainsMono-Regular.ttf` (опционально), `BUILD_INFO.txt`,
`OFL.txt`, `README_TEST.txt`. Артефакт хранится 90 дней; для долгого хранения
сделайте GitHub Release/тег.

Порядок использования: скачайте zip **из нужного запуска CI** → распакуйте
целиком в новый каталог → запустите `ZeroIDE.exe` (шрифт встроен) → проверьте →
при необходимости удалите эту папку → скачайте новую сборку. Не смешивайте
файлы от разных сборок; `build_id` сверяйте по логу/About/статус-строке.

См. также `docs/TESTING.md` (чек-лист и чтение лога) и `docs/BUILD.md`
(сборка, build_id, smoke-тест).

### Smoke-тест

`ZeroIDE.exe --selftest` (без окна/цикла сообщений) проверяет: шрифт зарегистрирован,
ConPTY создан, есть вывод, и ввод работает (`echo $env:COMPUTERNAME` → вывод имени компьютера; в логе `selftest: markerFound=1`).
Код возврата 0 = PASS, 1 = FAIL, 2 = инициализация.
В CI это запускается автоматически на `windows-2022`; ручной тест на вашей
Windows всё равно нужен (раннер может отличаться).

`ZeroIDE.exe --gui-smoke` дополнительно проверяет GUI без ручных действий:
один Scintilla/Edit, постоянная левая панель файлов с непустым деревом,
фокус/клик, открытие файла двойным кликом в существующем редакторе, ввод/
эхо терминала и отсутствие перекрытия панелей после ресайза. CI запускает
и его. Это синтетические сообщения, а не замена человеческому тесту.

## Версии зависимостей (через FetchContent/ручной размещение)

| Зависимость | Репозиторий | Тег |
|-------------|-------------|-----|
| Scintilla | https://github.com/mirror/scintilla.git | rel-5-5-2 |
| Lexilla | https://github.com/ScintillaOrg/lexilla.git | rel-5-6-0 |

## Зависимости

| Зависимость | Лицензия | Способ подключения |
|-------------|----------|-------------------|
| Scintilla | BSD-like | Статическая библиотека из исходников |
| Lexilla | BSD-like | Статическая библиотека из исходников |
| Windows SDK | Microsoft | Система (comctl32, comdlg32, shell32, ole32, user32, kernel32, advapi32, gdi32) |

Не требует: Node.js, Electron, Qt, Chromium, Python, .NET runtime.

## Поддерживаемые языки (MVP)

- HTML (подсветка синтаксиса)
- CSS (подсветка синтаксиса)
- JavaScript / JSX (подсветка через лексический JavaScript)
- TypeScript / TSX (подсветка через лексический JavaScript)
- Python (подсветка)

## Функции MVP

- Окно приложения с меню и панелью состояния
- Текстовый редактор на базе Scintilla
- Номера строк, подсветка текущей строки
- Открытие, редактирование, сохранение файлов
- Базовый поиск и замена (через Scintilla)
- Автозакрытие скобок и кавычек (через Scintilla)
- Настройка отступов (пробелы, 4 пробела)
- Выбор подсветки по расширению файла
- Терминал PowerShell (ConPTY, UTF-8) в отдельной панели
- Файловый менеджер с иконками папок/файлов; переключение без дублирования окон

## Известные ограничения

1. **Сборка/smoke — CI на Windows + MSVC.** Локально в этой среде нет MSVC/Windows SDK;
   интерактивный рантайм и конкретная Windows/сессия проверяются пользователем.
2. **Одна вкладка редактора.** Мультивкладочный интерфейс планируется на следующих этапах.
3. **Нет Preview, LSP, Git.** Планируются на следующих этапах.
4. **Scintilla и Lexilla нужно разместить в `third_party/`** (или использовать
   отдельный скрипт/FetchContent при сборке; см. `docs/BUILD.md`).
5. **WebView2 не используется на этапе MVP** — preview через внешний браузер запланировано позже.
6. **ConPTY** требует Windows 10 1809+/Server 2019+; на более старых ОС терминал может не запускаться.

## Проверка после сборки

Подробный чек-лист — в [docs/TESTING.md](docs/TESTING.md). Минимум:

1. Заголовок `Zero IDE`, About открывается; в логе/статус-строке совпадает `build_id`.
2. Терминал (`View > Terminal` или Ctrl+Shift+T): приглашение PowerShell, ввод
   отображается и выполняется. В логе — `pty: CreatePseudoConsole ok`,
   `pty: started`, `pty: read`, `pty: write`. Пусто/ошибка — смотреть
   `pty: CreatePseudoConsole ... hr=... win32=...` и `os: ...`.
3. Файловый менеджер (`View > File Explorer` или Ctrl+Shift+E): иконки, двойной
   клик открывает файл в том же редакторе, окно не дублируется. В логе —
   `children(...)` (один `Scintilla`/`SysTreeView32`) и `top(...)` (один
   `zero-ide-main-windows`; если 2 — два экземпляра/окна).
4. Шрифт JetBrains Mono в редакторе и терминале: в логе
   `font: embedded JetBrains Mono registered` (или `registered beside exe` при фолбэке).
   Если `embedded font resource not found` / `AddFontMemResourceEx failed` — проблема
   в ресурсах/сборке, а не в установке шрифта.

## Лицензия

Часть кода Zero IDE — собственная разработка. Scintilla и Lexilla распространяются
под своими собственными лицензиями (BSD-like). JetBrains Mono — SIL OFL 1.1
(`resources/fonts/OFL.txt`).