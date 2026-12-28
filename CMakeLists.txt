cmake_minimum_required(VERSION 3.15)
project(GigaIDE LANGUAGES CXX C)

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
# Опции сборки
# ---------------------------------------------------------------------------
option(GIGA_USE_FETCHCONTENT "Скачивать Scintilla и Lexilla автоматически при konfiguratsii (требуется сеть)" OFF)
option(GIGA_BUILD_TESTS "Собирать юнит-тесты" OFF)

# ---------------------------------------------------------------------------
# Директории第三方
# ---------------------------------------------------------------------------
set(GIGA_THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(SCINTILLA_DIR "${GIGA_THIRD_PARTY_DIR}/scintilla" CACHE PATH "Путь к исходникам Scintilla")
set(LEXILLA_DIR "${GIGA_THIRD_PARTY_DIR}/lexilla" CACHE PATH "Путь к исходникам Lexilla")

# ---------------------------------------------------------------------------
# Scintilla + Lexilla через FetchContent (опционально)
# ---------------------------------------------------------------------------
if(GIGA_USE_FETCHCONTENT)
    include(FetchContent)
    FetchContent_Declare(
        scintilla
        GIT_REPOSITORY https://github.com/mirror/scintilla.git
        GIT_TAG        rel-5-5-2
    )
    FetchContent_Declare(
        lexilla
        GIT_REPOSITORY https://github.com/ScintillaOrg/lexilla.git
        GIT_TAG        rel-5-6-0
    )
    FetchContent_MakeAvailable(scintilla lexilla)
    set(SCINTILLA_DIR "${scintilla_SOURCE_DIR}")
    set(LEXILLA_DIR "${lexilla_SOURCE_DIR}")
    message(STATUS "Scintilla source dir: ${SCINTILLA_DIR}")
    message(STATUS "Lexilla source dir: ${LEXILLA_DIR}")
endif()

# ---------------------------------------------------------------------------
# Проверка наличия исходников
# ---------------------------------------------------------------------------
if(NOT EXISTS "${SCINTILLA_DIR}/include/Scintilla.h")
    message(FATAL_ERROR
        "Scintilla не найден в ${SCINTILLA_DIR}.\n"
        "Скопируйте исходники Scintilla в third_party/scintilla,\n"
        "или включите -DGIGA_USE_FETCHCONTENT=ON для автоматической загрузки."
    )
endif()

if(NOT EXISTS "${LEXILLA_DIR}/include/ILexer.h")
    message(FATAL_ERROR
        "Lexilla не найден в ${LEXILLA_DIR}.\n"
        "Скопируйте исходники Lexilla в third_party/lexilla,\n"
        "или включите -DGIGA_USE_FETCHCONTENT=ON для автоматической загрузки."
    )
endif()

# ---------------------------------------------------------------------------
# Scintilla: статическая библиотека
# ---------------------------------------------------------------------------
file(GLOB SCINTILLA_CORE_SRC "${SCINTILLA_DIR}/src/*.cxx")
file(GLOB SCINTILLA_LEXLIB_SRC "${SCINTILLA_DIR}/lexlib/*.cxx")
file(GLOB SCINTILLA_WIN32_SRC "${SCINTILLA_DIR}/win32/*.cxx")

message(STATUS "Scintilla core sources: ${SCINTILLA_CORE_SRC}")
message(STATUS "Scintilla lexlib sources: ${SCINTILLA_LEXLIB_SRC}")
message(STATUS "Scintilla win32 sources: ${SCINTILLA_WIN32_SRC}")

if(NOT SCINTILLA_CORE_SRC AND NOT SCINTILLA_LEXLIB_SRC AND NOT SCINTILLA_WIN32_SRC)
    message(FATAL_ERROR
        "Не найдены исходные файлы Scintilla (*.cxx) в ${SCINTILLA_DIR}.\n"
        "Возможно, структура директорий в выбранной версии отличается от ожидаемой.\n"
        "Проверьте пути: src/, lexlib/, win32/"
    )
endif()

add_library(scintilla STATIC
    ${SCINTILLA_CORE_SRC}
    ${SCINTILLA_LEXLIB_SRC}
    ${SCINTILLA_WIN32_SRC}
)

target_include_directories(scintilla PUBLIC
    "${SCINTILLA_DIR}/include"
    "${SCINTILLA_DIR}/win32"
    "${SCINTILLA_DIR}/src"
    "${SCINTILLA_DIR}/lexlib"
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

message(STATUS "Lexilla sources: ${LEXILLA_SRC}")

if(NOT LEXILLA_SRC)
    message(FATAL_ERROR
        "Не найдены исходные файлы Lexilla (*.cxx) в ${LEXILLA_DIR}/src.\n"
        "Возможно, структура директорий в выбранной версии отличается от ожидаемой."
    )
endif()

add_library(lexilla STATIC ${LEXILLA_SRC})

target_include_directories(lexilla PUBLIC
    "${LEXILLA_DIR}/include"
)

target_link_libraries(lexilla PUBLIC scintilla)

if(MSVC)
    target_compile_definitions(lexilla PUBLIC UNICODE _UNICODE)
    target_compile_options(lexilla PRIVATE /W3 /permissive-)
endif()

# ---------------------------------------------------------------------------
# Основной исполняемый файл Giga IDE
# ---------------------------------------------------------------------------
add_executable(GigaIDE
    src/main.cpp
    src/core/application.cpp
    src/editor/editor_view.cpp
    src/filesystem/file_io.cpp
    resources/GigaIDE.rc
)

target_include_directories(GigaIDE PRIVATE
    src
)

target_link_libraries(GigaIDE PRIVATE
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
)

if(MSVC)
    target_compile_definitions(GigaIDE PRIVATE
        UNICODE
        _UNICODE
        WINVER=0x0A00          # Windows 10
        _WIN32_WINNT=0x0A00    # Windows 10
        _WIN32_WINNT_WIN10=0x0A00
        NOMINMAX               # не переопределять min/max из Windows.h
    )
    target_compile_options(GigaIDE PRIVATE /permissive-)
endif()

# ---------------------------------------------------------------------------
# Тесты (опционально, этап после MVP)
# ---------------------------------------------------------------------------
if(GIGA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
