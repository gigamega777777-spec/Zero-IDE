cmake_minimum_required(VERSION 3.15)
project(ZeroIDE LANGUAGES CXX C)

# ---------------------------------------------------------------------------
# Глобальные настройки компилятора
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # MSVC: максимально строгие предупреждения, без расширений, Unicode
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W4 /WX- /permissive- /Zc:__cplusplus")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /SUBSYSTEM:WINDOWS")
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /LTCG:incremental")
else()
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -std=c++17")
endif()

# ---------------------------------------------------------------------------
# Директории第三方
# ---------------------------------------------------------------------------
set(GIGA_THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(SCINTILLA_DIR "${GIGA_THIRD_PARTY_DIR}/scintilla" CACHE PATH "Путь к исходникам Scintilla")
set(LEXILLA_DIR "${GIGA_THIRD_PARTY_DIR}/lexilla" CACHE PATH "Путь к исходникам Lexilla")

# ---------------------------------------------------------------------------
# Проверка наличия исходников (загружаются через git clone перед CMake)
# ---------------------------------------------------------------------------
if(NOT EXISTS "${SCINTILLA_DIR}/include/Scintilla.h")
    message(FATAL_ERROR
        "Scintilla не найден в ${SCINTILLA_DIR}.\n"
        "Скопируйте исходники Scintilla в third_party/scintilla перед сборкой.\n"
        "Пример: git clone https://github.com/mirror/scintilla.git third_party/scintilla\n"
        "И переключитесь на нужный тег: git -C third_party/scintilla checkout rel-5-5-2"
    )
endif()

if(NOT EXISTS "${LEXILLA_DIR}/include/ILexer.h" AND
   NOT EXISTS "${LEXILLA_DIR}/include/Lexilla.h" AND
   NOT EXISTS "${LEXILLA_DIR}/Lexilla.h")
    message(FATAL_ERROR
        "Lexilla не найден в ${LEXILLA_DIR}.\n"
        "Не найдены ни include/ILexer.h, ни include/Lexilla.h, ни Lexilla.h.\n"
        "Скопируйте исходники Lexilla в third_party/lexilla перед сборкой."
    )
endif()

message(STATUS "Scintilla source dir: ${SCINTILLA_DIR}")
message(STATUS "Lexilla source dir: ${LEXILLA_DIR}")

# ---------------------------------------------------------------------------
# Scintilla: статическая библиотека
# ---------------------------------------------------------------------------
file(GLOB SCINTILLA_CORE_SRC "${SCINTILLA_DIR}/src/*.cxx")
file(GLOB SCINTILLA_WIN32_SRC "${SCINTILLA_DIR}/win32/*.cxx")

message(STATUS "Scintilla core sources: ${SCINTILLA_CORE_SRC}")
message(STATUS "Scintilla win32 sources: ${SCINTILLA_WIN32_SRC}")

if(NOT SCINTILLA_CORE_SRC AND NOT SCINTILLA_WIN32_SRC)
    message(FATAL_ERROR
        "Не найдены исходные файлы Scintilla (*.cxx) в ${SCINTILLA_DIR}.\n"
        "Проверьте пути: src/, win32/"
    )
endif()

add_library(scintilla STATIC
    ${SCINTILLA_CORE_SRC}
    ${SCINTILLA_WIN32_SRC}
)

target_include_directories(scintilla PUBLIC
    "${SCINTILLA_DIR}/include"
    "${SCINTILLA_DIR}/win32"
    "${SCINTILLA_DIR}/src"
)

if(MSVC)
    target_compile_definitions(scintilla PUBLIC UNICODE _UNICODE PLATFORM_WIN32)
    target_compile_options(scintilla PRIVATE /W3 /permissive-)
endif()

# Примечание о статической линковке Scintilla:
# Заголовки Scintilla используют макрос SCI_EXPORT для объявлений функций.
# При статической линковке SCI_EXPORT должен раскрываться в пустоту
# (без __declspec(dllimport)). Если линковка завершится ошибкой
# LNK2001/LNK2019 на символы Scintilla, возможно потребуется определить
# макрос SCI_STATIC (или аналогичный, зависимый от версии Scintilla)
# в target_compile_definitions(scintilla ...).
# Точное имя макроса зависит от версии Scintilla и требует проверки
# в заголовке Scintilla.h / Platform.h выбранной версии.

# ---------------------------------------------------------------------------
# Lexilla: статическая библиотека
# ---------------------------------------------------------------------------
file(GLOB LEXILLA_SRC "${LEXILLA_DIR}/src/*.cxx")
file(GLOB LEXILLA_LEXLIB_SRC "${LEXILLA_DIR}/lexlib/*.cxx")
file(GLOB LEXILLA_LEXERS_SRC "${LEXILLA_DIR}/lexers/*.cxx")

message(STATUS "Lexilla src sources: ${LEXILLA_SRC}")
message(STATUS "Lexilla lexlib sources: ${LEXILLA_LEXLIB_SRC}")
message(STATUS "Lexilla lexers sources: ${LEXILLA_LEXERS_SRC}")

if(NOT LEXILLA_SRC AND NOT LEXILLA_LEXLIB_SRC AND NOT LEXILLA_LEXERS_SRC)
    message(FATAL_ERROR
        "Не найдены исходные файлы Lexilla (*.cxx) в ${LEXILLA_DIR}.\n"
        "Проверьте структуру директорий выбранной версии."
    )
endif()

add_library(lexilla STATIC
    ${LEXILLA_SRC}
    ${LEXILLA_LEXLIB_SRC}
    ${LEXILLA_LEXERS_SRC}
)

target_include_directories(lexilla PUBLIC
    "${LEXILLA_DIR}/include"
    "${LEXILLA_DIR}/src"
    "${LEXILLA_DIR}/lexlib"
    "${LEXILLA_DIR}"
)

target_link_libraries(lexilla PUBLIC scintilla)

target_compile_features(lexilla PUBLIC cxx_std_20)

if(MSVC)
    target_compile_definitions(lexilla PUBLIC UNICODE _UNICODE)
    target_compile_options(lexilla PRIVATE /W3 /permissive-)
endif()

# ---------------------------------------------------------------------------
# Основной исполняемый файл Zero IDE
# ---------------------------------------------------------------------------
add_executable(ZeroIDE
    src/main.cpp
    src/core/application.cpp
    src/editor/editor_view.cpp
    src/filesystem/file_io.cpp
    src/project/file_explorer.cpp
    src/terminal/pty_session.cpp
    src/terminal/terminal_view.cpp
    resources/ZeroIDE.rc
)

target_include_directories(ZeroIDE PRIVATE
    src
    resources
)

target_link_libraries(ZeroIDE PRIVATE
    scintilla
    lexilla
    user32.lib
    kernel32.lib
    advapi32.lib
    comdlg32.lib
    shell32.lib
    ole32.lib
    gdi32.lib
    comctl32.lib
    imm32.lib
)

if(MSVC)
    target_compile_definitions(ZeroIDE PRIVATE
        UNICODE
        _UNICODE
        WINVER=0x0A00          # Windows 10
        _WIN32_WINNT=0x0A00    # Windows 10
        _WIN32_WINNT_WIN10=0x0A00
        NOMINMAX               # не переопределять min/max из Windows.h
    )
    target_compile_options(ZeroIDE PRIVATE /permissive- /utf-8)
endif()

# JetBrains Mono кладём рядом с exe: приложение регистрирует его через
# AddFontResourceEx(FR_PRIVATE), чтобы шрифт работал без установки в систему.
add_custom_command(TARGET ZeroIDE POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/JetBrainsMono-Regular.ttf"
        "$<TARGET_FILE_DIR:ZeroIDE>/JetBrainsMono-Regular.ttf"
    COMMENT "Copy JetBrains Mono font next to ZeroIDE.exe")

# ---------------------------------------------------------------------------
# Тесты (опционально, этап после MVP)
# ---------------------------------------------------------------------------
if(GIGA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
