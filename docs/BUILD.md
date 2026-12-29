# Инструкция по сборке Zero IDE (Windows)

## 1. Предварительные требования

| Компонент | Версия | Примечание |
|-----------|--------|------------|
| Windows | 10 / 11 | Целевая платформа |
| MSVC (Visual Studio 2022 или Build Tools) | Любая современная | Компонент "Разработка классических приложений на C++" |
| CMake | 3.15+ | Генератор проектов MSBuild или Ninja |
| Git | Любая | Для клонирования Scintilla / Lexilla |

## 2. Получение исходников Scintilla и Lexilla

Zero IDE не включает исходники Scintilla и Lexilla напрямую. Их нужно разместить в `third_party/`.

### Вариант A: Git submodules (рекомендуется)

Из корня репозитория Zero IDE:

```cmd
git submodule add https://github.com/scintillaorg/scintilla.git third_party/scintilla
git submodule add https://github.com/scintillaorg/lexilla.git third_party/lexilla
git submodule update --init --recursive
```

### Вариант B: Ручная копия

1. Скачайте архивы Scintilla и Lexilla с GitHub.
2. Распакуйте в `third_party/scintilla` и `third_party/lexilla` соответственно.
3. Убедитесь, что пути:
   - `third_party/scintilla/include/Scintilla.h` существует.
   - `third_party/lexilla/include/ILexer.h` существует.

### Вариант C: Автоматическая загрузка при konfiguratsii (требуется сеть)

```cmd
cmake -S . -B build -DGIGA_USE_FETCHCONTENT=ON
```

Версии зависимостей (фиксированы в CMakeLists.txt):

| Зависимость | Репозиторий | Тег |
|-------------|-------------|-----|
| Scintilla | https://github.com/mirror/scintilla.git | rel-5-5-2 |
| Lexilla | https://github.com/ScintillaOrg/lexilla.git | rel-5-6-0 |

## 3. Настройка CMake

```cmd
:: Из корня репозитория Zero IDE
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
```

Параметры:
- `-G "Visual Studio 17 2022"` — генератор для MSVC (можно заменить на `Ninja`).
- `-A x64` — архитектура x64 (можно `Win32` для 32-бит).
- `-DGIGA_USE_FETCHCONTENT=ON` — скачивать Scintilla/Lexilla автоматически.
- `-DGIGA_BUILD_TESTS=ON` — собирать тесты (планируются, пока пусто).

## 4. Сборка

```cmd
cmake --build build --config Release
```

Готовые файлы:
```
build\Release\ZeroIDE.exe
build\Release\JetBrainsMono-Regular.ttf
```

Артефакт GitHub Actions (`ZeroIDE-windows-x64.zip`) содержит оба файла; запускайте
`ZeroIDE.exe` из распакованной папки, чтобы шрифт был рядом с exe.

Для отладочной сборки замените `Release` на `Debug`.

## 5. Запуск

```cmd
build\Release\ZeroIDE.exe
```

## 6. Проверка

После запуска должно открыться пустое окно Zero IDE с меню (File, Edit, View, Help) и строкой состояния. Можно открыть файл через `File > Open` или `Ctrl+O`.

Терминал и файловый менеджер проверяются по чек-листу в [TESTING.md](TESTING.md). Диагностический журнал пишется в `%TEMP%\ZeroIDE.log`; откройте его через `Help > Open log` (Ctrl+Shift+L). В журнале есть строки `font: registered`, `pty: started`, `pty: read`, `pty: write`, а также `layout(...)` со списком дочерних окон — по ним локализуются пустой терминал, отсутствие шрифта и дублирование окон.

## 7. Устранение проблем

### Ошибка: `InitializeScintilla` не найден при линковке

Scintilla должна экспортировать функцию `InitializeScintilla(HINSTANCE)`. Если ваша версия Scintilla называет её иначе:

1. Найдите функцию регистрации оконного класса "Scintilla" в исходниках Scintilla (`scintilla/win32/ScintillaWin.cxx`).
2. Переименуйте объявление в `src/core/application.h` и вызов в `src/core/application.cpp`.
3. Либо реализуйте `InitializeScintilla` в `src/platform/windows/win32_main.cpp`.

### Ошибка: `STATUSCLASSNAME` не найден

Требуется подключить `<commctrl.h>` и ссылку на `comctl32.lib`. Уже добавлено в `CMakeLists.txt`.

### Ошибка: ресурсы (.rc) не компилируются

Убедитесь, что в Visual Studio установлен компонент компилятора ресурсов Windows (входит в обычный набор C++).

## 8. Размер и производительность (ориентиры)

- Размер `ZeroIDE.exe` (Release): < 5 МБ.
- Холодный запуск: < 1 с.
- Рабочий набор в простое: 30–50 МБ.

## 9. Кроссплатформенность (будущее)

Linux-порт планируется через отдельную платформенную подсистему в `src/platform/linux/`. На данный момент собирается только под Windows.
