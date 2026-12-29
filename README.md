# Zero IDE

Минималистичная, высокопроизводительная среда разработки для компьютеров с ограниченными ресурсами.

**Цель:** максимальная производительность, минимальное потребление оперативной памяти, только необходимые функции.

## Технологический стек (MVP)

| Компонент | Технология |
|-----------|------------|
| Язык | C++17 |
| Сборка | CMake 3.15+, MSVC (Windows) |
| Интерфейс | Win32 API ( native окна, меню, диалоги ) |
| Редактор | Scintilla + Lexilla (статические библиотеки) |
| Файловые операции | Win32 API, C++17 filesystem |
| Строка состояния | Windows Common Controls (comctl32) |

## Структура репозитория

```
ZeroIDE/
├── CMakeLists.txt          # Конфигурация сборки
├── README.md               # Этот файл
├── docs/
│   ├── ARCHITECTURE.md     # Архитектура MVP
│   ├── BUILD.md            # Инструкции сборки
│   └── ROADMAP.md          # План развития
├── src/
│   ├── main.cpp            # WinMain точка входа
│   ├── core/
│   │   ├── application.h   # Класс Application (главное окно, цикл сообщений)
│   │   └── application.cpp
│   ├── editor/
│   │   ├── editor_view.h   # Обёртка над Scintilla (открытие/сохранение, подсветка)
│   │   └── editor_view.cpp
│   ├── filesystem/
│   │   ├── file_io.h       # Чтение/запись файлов (UTF-8)
│   │   └── file_io.cpp
│   └── platform/
│       └── windows/
│           └── win32_main.cpp  # Платформенно-зависимый код Windows
├── resources/
│   ├── ZeroIDE.rc          # Меню, акселераторы
│   ├── resource.h          # Идентификаторы ресурсов
│   └── fonts/
│       ├── JetBrainsMono-Regular.ttf  # Шрифт (OFL), кладётся рядом с exe
│       └── OFL.txt                   # Лицензия шрифта
└── third_party/
    ├── scintilla/          # Исходники Scintilla (склонировать отдельно)
    └── lexilla/            # Исходники Lexilla (склонировать отдельно)
```

## Сборка на Windows

### Предварительные требования

1. **Visual Studio 2022** (или Visual Studio Build Tools) с компонентом "Разработка классических приложений на C++".
2. **CMake 3.15 или новее**.
3. **Scintilla** и **Lexilla** — исходники в `third_party/scintilla` и `third_party/lexilla`,
   или загружаются автоматически через CMake FetchContent (см. ниже).

### Пошаговая сборка

```cmd
:: 1. Клонируем Scintilla и Lexilla (из корня репозитория Zero IDE)
git submodule add https://github.com/scintillaorg/scintilla.git third_party/scintilla
git submodule add https://github.com/scintillaorg/lexilla.git third_party/lexilla
:: или просто скопировать исходники в third_party/

:: 2. Настраиваем CMake
cmake -S . -B build -G "Visual Studio 17 2022" -A x64

:: 3. Собираем
cmake --build build --config Release

:: 4. Готовые файлы (exe и шрифт рядом):
build\Release\ZeroIDE.exe
build\Release\JetBrainsMono-Regular.ttf
```

Также можно использовать Ninja:

```cmd
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### Готовый артефакт

GitHub Actions собирает `ZeroIDE.exe` и `JetBrainsMono-Regular.ttf` в архив
`ZeroIDE-windows-x64.zip`. Распакуйте архив и запустите `ZeroIDE.exe` из этой папки —
шрифт должен остаться рядом с exe (приложение регистрирует его через
`AddFontResourceEx` с `FR_PRIVATE`, отдельная установка не нужна).

### Версии зависимостей (через FetchContent)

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
- Python (подсветка синтаксиса)

## Функции MVP

- Окно приложения с меню и панелью состояния
- Текстовый редактор на базе Scintilla
- Номера строк, подсветка текущей строки
- Открытие, редактирование, сохранение файлов
- Несколько вкладок (по одному контроллеру Scintilla на вкладку — в تطويرе)
- Базовый поиск и замена (через Scintilla)
- Автозакрытие скобок и кавычек (через Scintilla)
- Настройка отступов (пробелы, 4 пробела)
- Выбор подсветки по расширению файла
- Терминал PowerShell (ConPTY) в отдельной панели
- Файловый менеджер с иконками папок и файлов

## Известные ограничения

1. **Сборка проверяется только на Windows + MSVC.** В этой репозиторной среде нет MSVC/Windows SDK, поэтому компиляция не была локально запущена. Возможно потребуется донастройка имён функций Scintilla (например, `InitializeScintilla`).
2. **Одна вкладка редактора.** Мультивкладочный интерфейс планируется на следующих этапах.
3. **Нет терминала, Preview, LSP, Git.** Ожидаются на этапах после MVP.
4. **Scintilla и Lexilla нужно клонировать вручную** в `third_party/` или использовать `-DGIGA_USE_FETCHCONTENT=ON`.
5. **WebView2 не используется на этапе MVP** — preview через внешний браузер запланировано позже.
6. **Сборка и запуск проверен только на Windows + MSVC** (CI). В Linux-среде не собирается.

## Проверка после сборки

Подробный чек-лист — в [docs/TESTING.md](docs/TESTING.md). Минимум:

1. Заголовок `Zero IDE`, About открывается.
2. Терминал (`View > Terminal` или Ctrl+Shift+T): виден приглашение PowerShell, ввод отображается и выполняется. Если окно пустое — `Help > Open log` и проверьте строки `pty: started`, `pty: read`, `pty: write`.
3. Файловый менеджер (`View > File Explorer` или Ctrl+Shift+E): иконки папок/файлов, двойной клик по файлу открывает его в том же редакторе, окно редактора не дублируется. Если дублирование осталось — приложение в лог пишет все дочерние окна и их rect (`children(...)`), по нему можно точно локализовать причину.
4. Шрифт JetBrains Mono в редакторе и терминале (артефакт содержит TTF рядом с exe; если шрифт не подхватился, в логе будет `font: bundled font not found`).

## Лицензия

Часть кода Zero IDE — собственная разработка. Scintilla и Lexilla распространяются под своими собственными лицензиями (BSD-like).
