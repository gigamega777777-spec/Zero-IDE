# Тестирование Zero IDE

CI (GitHub Actions, Windows/MSVC) — это гейт сборки + smoke-тест: он проверяет,
что проект компилируется, что артефакт содержит `ZeroIDE.exe` (шрифт встроен
в exe), и что запуск `--selftest` проходит: регистрация JetBrains Mono, создание
ConPTY, приход вывода и круг «ввод → вывод» (`echo $env:COMPUTERNAME` → вывод имени компьютера; в логе `selftest: markerFound=1`).
В CI exe запускается **без TTF рядом**, чтобы проверить именно встроенный шрифт.
Рантайм-поведение всё равно нужно проверять на конкретной Windows пользователя:
CI-раннер может отличаться версией/сессией/настройками.

## Независимые (версионированные) сборки

- Каждый push/manual run создаёт **новый артефакт** с уникальным `build_id`
  в имени файла: `ZeroIDE-windows-x64-<build_id>.zip`.
- `build_id` вида `zeroide-<YYYYMMDD>-<sha>[-dirty][-ci<run>]`: дата/коммит
  (+ пометки локальных правок и номера CI-run). Он есть в имени zip,
  `BUILD_INFO.txt`, заголовке `ZeroIDE.log`, About и строке состояния.
- Скачивайте **именно тот артефакт/запуск**, который тестируете, не смешивайте
  файлы от разных сборок. Артефакты хранятся 90 дней; для долгого хранения
  сделайте GitHub Release/тег.
- Порядок: скачали zip → распаковали **всю папку** → запустили `ZeroIDE.exe`
  (шрифт встроен, TTF не обязателен) → проверили → при необходимости удалили
  папку/старую сборку → скачали новую сборку. Старый exe и новый не должны
  меняться местами; если сомневаетесь, сверьте `build_id` в логе/About/статус-строке.
- CI — build+smoke gate, не замена ручному тесту на вашей Windows. Runtime-проверки
  (терминал, иконки, дублирование окон) выполняйте на целевой машине.

## Критерии приёмки

1. **Сборка/идентификация:** workflow зелёный; zip содержит `ZeroIDE.exe`,
   `BUILD_INFO.txt`, `OFL.txt`, опционально TTF; в логе первая строка
   `log: build=<build_id> exe=... log=...`, `build_id` совпадает с именем zip.
2. **Шрифт:** в логе `font: embedded JetBrains Mono registered` (или
   `registered beside exe` при фолбэке); редактор и терминал используют
   JetBrains Mono. Если `font: embedded font resource not found` или
   `AddFontMemResourceEx failed` — проблема в ресурсах/сборке, не в установке.
3. **Терминал:** `View > Terminal` (Ctrl+Shift+T) показывает приглашение PowerShell;
   ввод отображается/выполняется; Ctrl+C прерывает; resizing обновляет размер.
   В логе: `pty: CreatePseudoConsole ok`, `pty: started pid=...`,
   `pty: read ... preview=...PS...`, `pty: write ... preview=...`.
   При сбое: `pty: CreatePseudoConsole attempt N failed hr=0x... win32=...`
   и строка `os: version=... build=...`.
4. **Файловый менеджер:** `View > File Explorer` (Ctrl+Shift+E) показывает дерево
   с иконками; двойной клик открывает файл в том же редакторе (без второго окна);
   переключение не оставляет дублей/призраков. В логе `layout(...)`, `children(...)`
   и `top(...)`: ровно один `Scintilla`, один `SysTreeView32`, и
   `zero-ide-main-windows=1` (если 2 — два экземпляра/окна, проверьте).
5. **Стек:** C++17/CMake/MSVC/Win32/Scintilla+Lexilla, без Electron/Qt/Chromium.

## Как проверить

1. Скачайте zip из нужного запуска CI (Artifacts), распакуйте целиком в новый
   каталог (например, `%USERPROFILE%\Downloads\ZeroIDE-<build_id>`). Запустите
   `ZeroIDE.exe`. Проверьте, что `build_id` в логе/About/статус-строке соответствует
   имени zip. Шрифт встроен; TTF можно не класть, но если он есть рядом — это
   фолбэк.
2. Откройте `Help > Open log` (Ctrl+Shift+L). Журнал — `ZeroIDE.log` рядом с exe,
   если каталог записывается, иначе `%TEMP%\ZeroIDE.log`. Первая строка —
   `log: build=... exe=... log=...`. Перед повторным запуском не блокируйте журнал.
3. Пройдите чек-лист; в конце сохраните/скопируйте **текст** журнала (особенно
   строки `log: build=`, `font:`, `pty:`, `terminal:`, `layout(`, `children(`,
   `top(`).
4. Если что-то не так — пришлите текст журнала и короткое описание. По логу можно
   определить: какая сборка запущена, найден ли шрифт, дошёл ли ConPTY/вывод,
   какие окна реально существуют (включая top-level и PID).

## Чек-лист

| # | Действие | Ожидаемый результат | Признак в логе |
|---|----------|---------------------|----------------|
| 1 | Запуск | Окно Zero IDE, меню, строка состояния с build_id | `app: init start build=...`, `font: embedded ... registered`, `app: initialized`, `top(init): zero-ide-main-windows=1` |
| 2 | Ввод в редакторе, открыть .html | Текст, подсветка, JetBrains Mono | `editor: JetBrains Mono 10 applied...` (или `unavailable... fallback`) |
| 3 | `View > Terminal` | Панель, приглашение `PS ...>` | `pty: CreatePseudoConsole ok`, `pty: started`, `pty: read ... preview=...PS...`; **нет** `start failed` |
| 4 | Ввести `echo hello`, Enter | Вывод `hello` в терминале | `pty: write ... preview=echo hello`; `pty: read ... hello` |
| 5 | Ctrl+C в долгом процессе (`ping -t`) | Остановка процесса, prompt возвращается | `pty: write` с 0x03 (в preview как `.`), чтение продолжается |
| 6 | Изменить размер окна | Консоль переразмерается, prompt/вывод живы | `terminal: resize ...`, `pty: resize` (если логируется) |
| 7 | `View > File Explorer` | Дерево с иконками, без дубля редактора | `layout(explorer)`, `children(explorer)` — один Scintilla; `top(explorer)` — один main |
| 8 | Двойной клик по файлу в дереве | Файл открывается в том же редакторе, заголовок обновляется | `layout(explorer)` без нового Scintilla |
| 9 | Скрыть/показать explorer и terminal | Панели появляются/исчезают, редактор занимает место, без дублей | `layout(...)` при каждом переключении; `top(...)` без новых main |
| 10 | Help > Open log | Открывается журнал | Файл существует, строки растут |
| 11 | CI smoke (если есть доступ к логам run) | `--selftest` PASS: шрифт, ConPTY, вывод, маркер | `selftest: PASS`, `selftest: markerFound=1` |

## Как читать журнал при сбоях

- **Терминал пустой, нет `pty: started`:** не удалось создать псевдоконсоль/процесс.
  Смотрите `pty: CreatePseudoConsole attempt ... failed hr=0x... win32=...`,
  `os: version/build`, типы пайлов (`type=0x3` = pipe), `CreateProcessW failed`.
  Код 122 (`ERROR_INSUFFICIENT_BUFFER`) и HRESULT — в логе; 122 как `GetLastError()`
  может быть не HRESULT, поэтому теперь логируется HRESULT.
- **Есть `pty: started` и `pty: read`, но в окне ничего:** вывод доходит до приложения,
  проблема в отображении/фокусе/шрифте; проверьте, что панель видима и фокус в ней.
  Если `pty: read` есть, а `terminal: edit len=0` — проблема в дозаписи/кодировке.
- **Нет `pty: read`, но `pty: started`:** дочерний процесс не пишет (профиль/зависимости)
  или pipe конец перепутан; в текущей сборке поток UTF-8, ввод/вывод — UTF-8.
- **Тип не появляется:** нет `pty: write`; проверьте фокус/клавишу (WM_CHAR/подкласс EDIT).
- **Дубль окна:** в `children(...)` должны быть одни `Scintilla` и `SysTreeView32`.
  Если два — пришлите лог: HWND/class/rect/PID покажут источник. Если
  `zero-ide-main-windows=2` — два экземпляра/окна (например, старый экземпляр ещё
  работает); закройте его или тестируйте одну сборку за раз. Если один main, но текст
  виден дважды (призрак) — это repaint-артефакт; в текущей сборке переключение
  делает `InvalidateRect`/`RedrawWindow(... RDW_ALLCHILDREN)`; оставьте лог и повторите.
- **Шрифт не JetBrains Mono:** в логе `font: embedded font resource not found`,
  `AddFontMemResourceEx failed`, `font: bundled font not found` или
  `editor: ... unavailable ... fallback`. Проверьте, что exe из того zip, где шрифт
  встроен (или TTF рядом), и что `build_id` совпадает.
- **Консоль показывает «кракозябры»:** проверьте `pty: read preview` и что в сборке
  UTF-8 (не UTF-16LE); при необходимости пришлите первые строки лога.

## Известные ограничения проверки

- Локально нет Windows/MSVC: компиляцию и smoke-тест (в т.ч. ConPTY) проверяет CI на
  `windows-2022`; интерактивный рантайм и конкретная Windows/сессия — только у пользователя.
- JetBrains Mono распространяется под SIL OFL 1.1; лицензия — `resources/fonts/OFL.txt`
  (в архиве также `OFL.txt`).
- КонPTY — Windows 10 1809+ / Server 2019+; на более старых ОС терминал может не
  запускаться (в логе будет HRESULT/ошибка CreatePseudoConsole).