cmake_minimum_required(VERSION 3.16)
project(tome VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(TOME_TARGET_KOBO "Build Kobo Libra Colour (MT8113) Linux HAL" OFF)
option(TOME_BUILD_SIMULATOR "Build optional SDL2 desktop simulator" ON)
option(TOME_USE_MUPDF "Use MuPDF for PDF rendering when available" ON)
option(TOME_BUILD_TESTS "Build offline unit and integration tests" ON)

find_package(PkgConfig REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(GUMBO REQUIRED IMPORTED_TARGET gumbo)
pkg_check_modules(MD4C REQUIRED IMPORTED_TARGET md4c)
pkg_check_modules(EXPAT REQUIRED IMPORTED_TARGET expat)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)

set(TOME_HAS_SDL2 OFF)
if(TOME_BUILD_SIMULATOR AND NOT TOME_TARGET_KOBO)
    pkg_check_modules(SDL2 IMPORTED_TARGET sdl2)
    if(SDL2_FOUND)
        set(TOME_HAS_SDL2 ON)
    endif()
endif()

set(TOME_HAS_MUPDF OFF)
set(TOME_MUPDF_LIBS "")
set(TOME_MUPDF_INCLUDE_DIRS "")
if(TOME_USE_MUPDF)
    if(TOME_TARGET_KOBO)
        # Debian armhf ships static libmupdf.a / libmupdf-third.a in /usr/lib,
        # and its mupdf.pc omits several transitive link flags needed for GNU ld.
        find_path(MUPDF_INCLUDE_DIR mupdf/fitz.h
            PATHS /usr/include
            NO_CMAKE_FIND_ROOT_PATH
        )
        find_library(MUPDF_LIBRARY NAMES mupdf
            PATHS /usr/lib /usr/lib/arm-linux-gnueabihf
            NO_CMAKE_FIND_ROOT_PATH
        )
        if(MUPDF_INCLUDE_DIR AND MUPDF_LIBRARY)
            set(TOME_HAS_MUPDF ON)
            set(TOME_MUPDF_INCLUDE_DIRS "${MUPDF_INCLUDE_DIR}")
            list(APPEND TOME_MUPDF_LIBS "${MUPDF_LIBRARY}")
            foreach(_mupdf_dep mupdf-third mujs openjp2 jbig2dec jpeg lcms2 gumbo freetype harfbuzz png z m pthread)
                unset(_mupdf_dep_lib CACHE)
                find_library(_mupdf_dep_lib NAMES "${_mupdf_dep}"
                    PATHS /usr/lib /usr/lib/arm-linux-gnueabihf
                    NO_CMAKE_FIND_ROOT_PATH
                )
                if(_mupdf_dep_lib)
                    list(APPEND TOME_MUPDF_LIBS "${_mupdf_dep_lib}")
                endif()
            endforeach()
            unset(_mupdf_dep_lib CACHE)
        else()
            message(FATAL_ERROR "TOME_USE_MUPDF=ON for Kobo target, but libmupdf / mupdf/fitz.h not found.")
        endif()
    else()
        pkg_check_modules(MUPDF IMPORTED_TARGET mupdf)
        if(MUPDF_FOUND)
            set(TOME_HAS_MUPDF ON)
        else()
            find_path(MUPDF_INCLUDE_DIR mupdf/fitz.h)
            find_library(MUPDF_LIBRARY NAMES mupdf)
            if(MUPDF_INCLUDE_DIR AND MUPDF_LIBRARY)
                set(TOME_HAS_MUPDF ON)
                set(TOME_MUPDF_INCLUDE_DIRS "${MUPDF_INCLUDE_DIR}")
                list(APPEND TOME_MUPDF_LIBS "${MUPDF_LIBRARY}")
                foreach(_mupdf_dep mupdf-third mujs openjp2 jbig2dec jpeg lcms2 gumbo freetype harfbuzz png z m pthread)
                    unset(_mupdf_dep_lib CACHE)
                    find_library(_mupdf_dep_lib NAMES "${_mupdf_dep}")
                    if(_mupdf_dep_lib)
                        list(APPEND TOME_MUPDF_LIBS "${_mupdf_dep_lib}")
                    endif()
                endforeach()
                unset(_mupdf_dep_lib CACHE)
            endif()
        endif()
    endif()
endif()

# Generate embedded OFL font C++ sources from assets/fonts/
set(GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(EMBEDDED_FONTS_HPP "${GENERATED_DIR}/embedded_fonts.hpp")
set(EMBEDDED_FONTS_CPP "${GENERATED_DIR}/embedded_fonts.cpp")
set(EMBEDDED_DOMAINS_HPP "${GENERATED_DIR}/embedded_domains.hpp")
set(EMBEDDED_DOMAINS_CPP "${GENERATED_DIR}/embedded_domains.cpp")

add_custom_command(
    OUTPUT "${EMBEDDED_FONTS_HPP}" "${EMBEDDED_FONTS_CPP}"
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_fonts.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts"
            "${GENERATED_DIR}"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_fonts.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Academico-Regular.otf"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Academico-Bold.otf"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Academico-Italic.otf"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Academico-BoldItalic.otf"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Lato-Regular.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Lato-RegularItalic.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/SourceCodePro-Regular.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/SourceCodePro-Bold.ttf"
    COMMENT "Embedding OFL fonts into C++ sources"
    VERBATIM
)

add_custom_command(
    OUTPUT "${EMBEDDED_DOMAINS_HPP}" "${EMBEDDED_DOMAINS_CPP}"
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_domains.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/domains.json"
            "${GENERATED_DIR}"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_domains.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/domains.json"
    COMMENT "Embedding Books API domains into C++ sources"
    VERBATIM
)

set(TOME_CORE_SOURCES
    "${EMBEDDED_FONTS_CPP}"
    "${EMBEDDED_DOMAINS_CPP}"
    src/hal/gesture.cpp
    src/hal/mock/mock_hal.cpp
    src/doc/document.cpp
    src/doc/zip_reader.cpp
    src/doc/html_document.cpp
    src/doc/epub_document.cpp
    src/doc/markdown_document.cpp
    src/doc/text_document.cpp
    src/doc/pdf_document.cpp
    src/render/font_manager.cpp
    src/render/canvas.cpp
    src/render/kaleido_color.cpp
    src/layout/hyphenator.cpp
    src/layout/paginator.cpp
    src/library/database.cpp
    src/net/json_lite.cpp
    src/net/books_api_client.cpp
    src/net/opds_client.cpp
    src/ui/components.cpp
    src/ui/settings_view.cpp
    src/ui/online_books_view.cpp
    src/ui/app.cpp
)

if(TOME_TARGET_KOBO OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND TOME_CORE_SOURCES
        src/hal/kobo/kobo_display.cpp
        src/hal/kobo/kobo_input.cpp
        src/hal/kobo/kobo_frontlight.cpp
        src/hal/kobo/kobo_power_wifi.cpp
        src/hal/kobo/kobo_bluetooth.cpp
        src/hal/kobo/kobo_ssh_service.cpp
    )
endif()

if(TOME_HAS_SDL2)
    list(APPEND TOME_CORE_SOURCES src/hal/mock/sdl_display.cpp)
endif()

add_library(tome_core STATIC ${TOME_CORE_SOURCES})

target_include_directories(tome_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${GENERATED_DIR}"
)

target_compile_options(tome_core PRIVATE -Wall -Wextra -Wpedantic)

target_link_libraries(tome_core
    PUBLIC
        PkgConfig::FREETYPE
        PkgConfig::HARFBUZZ
        PkgConfig::GUMBO
        PkgConfig::MD4C
        PkgConfig::EXPAT
        PkgConfig::CURL
        PkgConfig::SQLITE3
        PkgConfig::ZLIB
)

if(TOME_TARGET_KOBO OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(tome_core PUBLIC TOME_HAS_KOBO_HAL=1)
endif()

if(TOME_HAS_SDL2)
    target_compile_definitions(tome_core PUBLIC TOME_HAS_SDL2=1)
    target_link_libraries(tome_core PUBLIC PkgConfig::SDL2)
endif()

if(TOME_HAS_MUPDF)
    target_compile_definitions(tome_core PUBLIC TOME_HAS_MUPDF=1)
    if(TOME_MUPDF_LIBS)
        target_include_directories(tome_core PUBLIC ${TOME_MUPDF_INCLUDE_DIRS})
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            target_link_libraries(tome_core PUBLIC "-Wl,--start-group" ${TOME_MUPDF_LIBS} "-Wl,--end-group")
        else()
            target_link_libraries(tome_core PUBLIC ${TOME_MUPDF_LIBS})
        endif()
    else()
        target_link_libraries(tome_core PUBLIC PkgConfig::MUPDF)
    endif()
endif()

add_executable(tome src/main.cpp)
target_link_libraries(tome PRIVATE tome_core)
target_compile_options(tome PRIVATE -Wall -Wextra -Wpedantic)

if(TOME_BUILD_TESTS)
    enable_testing()
    add_executable(tome_tests tests/test_main.cpp)
    target_link_libraries(tome_tests PRIVATE tome_core)
    target_compile_options(tome_tests PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME tome_offline_tests COMMAND tome_tests)
endif()

message(STATUS "Tome configuration:")
message(STATUS "  Version:        ${PROJECT_VERSION}")
message(STATUS "  Kobo HAL:       ${TOME_TARGET_KOBO} (system=${CMAKE_SYSTEM_NAME})")
message(STATUS "  SDL2 simulator: ${TOME_HAS_SDL2}")
message(STATUS "  MuPDF backend:  ${TOME_HAS_MUPDF}")
message(STATUS "  Tests:          ${TOME_BUILD_TESTS}")
