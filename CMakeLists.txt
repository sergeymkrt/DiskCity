cmake_minimum_required(VERSION 3.22)
project(DiskCity VERSION 0.0.1 LANGUAGES CXX)

# BambouI собирается отдельно (tools/build-bamboui.ps1 или .sh) и подключается готовым.
set(BAMBOUI_DIR "" CACHE PATH "Папка установленного BambouI: include, lib, bin")

# Версия: первые два числа отсюда, третье - номер сборки в CI, как у релиза.
set(DISKCITY_BUILD "0" CACHE STRING "Номер сборки")
set(DISKCITY_VERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${DISKCITY_BUILD}")
file(WRITE "${CMAKE_BINARY_DIR}/version.txt" "${DISKCITY_VERSION}")
# Откуда установленная программа берёт обновления. Меняется только для проверки в CI.
set(DISKCITY_RELEASES "https://github.com/sergeymkrt/diskcity/releases" CACHE STRING "Страница релизов")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
if(MSVC)
    # /MD, как у готового Dawn и зависимостей x64-windows-static-md.
    set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
    add_compile_options(/utf-8 /W4 /permissive- /Zc:__cplusplus)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
else()
    add_compile_options(-Wall -Wextra)
endif()

enable_testing()

# core: сканер, дерево, раскладка. Не знает ни про окно, ни про BambouI.
find_package(Threads REQUIRED)
add_library(diskcity_core STATIC core/src/tree.cpp core/src/file_type.cpp
            core/src/scanner.cpp core/src/layout.cpp core/src/text.cpp
            core/src/search.cpp core/src/overview.cpp core/src/folders.cpp core/src/history.cpp core/src/csv.cpp core/src/duplicates.cpp core/src/sweep.cpp core/src/trash.cpp core/src/update.cpp)
target_include_directories(diskcity_core PUBLIC core/include)
target_link_libraries(diskcity_core PUBLIC Threads::Threads)
if(WIN32)
    target_sources(diskcity_core PRIVATE core/src/windows_fs.cpp core/src/windows_trash.cpp core/src/windows_update.cpp)
    target_link_libraries(diskcity_core PUBLIC shell32 ole32 uuid advapi32 winhttp bcrypt)
else()
    target_sources(diskcity_core PRIVATE core/src/linux_fs.cpp)
endif()

# view: камера, выбор мышью, упрощение вдали. Математика без окна и видеокарты.
add_library(diskcity_view STATIC scene/src/city_model.cpp scene/src/lod.cpp scene/src/pick.cpp)
target_include_directories(diskcity_view PUBLIC scene/include)
target_link_libraries(diskcity_view PUBLIC diskcity_core)
set_target_properties(diskcity_view PROPERTIES POSITION_INDEPENDENT_CODE ON)

foreach(name scanner layout camera city search overview folders history rescan duplicates sweep trash update)
    add_executable(${name}_test tests/${name}_test.cpp)
    target_link_libraries(${name}_test PRIVATE diskcity_view)
    add_test(NAME ${name} COMMAND ${name}_test)
endforeach()
target_sources(city_test PRIVATE app/demo.cpp)
target_sources(search_test PRIVATE app/demo.cpp)
target_sources(overview_test PRIVATE app/demo.cpp)
target_sources(history_test PRIVATE app/demo.cpp)

if(WIN32)
    add_executable(windows_test tests/windows_test.cpp)
    target_link_libraries(windows_test PRIVATE diskcity_core CldApi)
    add_test(NAME windows COMMAND windows_test)

    # С манифестом программы: длинные пути и корзина ведут себя как в ней самой.
    add_executable(windows_trash_test tests/windows_trash_test.cpp app/DiskCity.manifest)
    target_link_libraries(windows_trash_test PRIVATE diskcity_core)
    add_test(NAME windows_trash COMMAND windows_trash_test)
    set_tests_properties(windows_trash PROPERTIES TIMEOUT 120) # вдруг Windows откроет окно и будет ждать

    # Проверочная программа этапа 1.
    add_executable(DiskCityScan scan_tool/main.cpp scan_tool/plan.cpp app/DiskCity.manifest)
    target_link_libraries(DiskCityScan PRIVATE diskcity_core shell32 ole32)
else()
    add_executable(linux_test tests/linux_test.cpp)
    target_link_libraries(linux_test PRIVATE diskcity_core)
    add_test(NAME linux COMMAND linux_test)
endif()

option(DISKCITY_CORE_ONLY "Собрать только core и его тесты" OFF)
if(DISKCITY_CORE_ONLY)
    return()
endif()

if(NOT EXISTS "${BAMBOUI_DIR}/include/bamboo/bamboo.hpp")
    message(FATAL_ERROR "BAMBOUI_DIR не указывает на установленный BambouI: '${BAMBOUI_DIR}'")
endif()
find_library(BAMBOUI_LIBRARY bamboo PATHS "${BAMBOUI_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
add_library(bamboui INTERFACE)
target_include_directories(bamboui SYSTEM INTERFACE "${BAMBOUI_DIR}/include")
target_link_libraries(bamboui INTERFACE "${BAMBOUI_LIBRARY}")

# scene: рендер города. Из BambouI берёт только заголовок C ABI, с самой
# библиотекой не линкуется.
add_library(diskcity_scene SHARED scene/src/scene.cpp)
target_include_directories(diskcity_scene PUBLIC scene/include PRIVATE "${BAMBOUI_DIR}/include")
target_compile_definitions(diskcity_scene PRIVATE DISKCITY_SCENE_BUILD)
target_link_libraries(diskcity_scene PRIVATE diskcity_view)

add_executable(DiskCity WIN32 app/main.cpp app/demo.cpp app/loader.cpp)
target_link_libraries(DiskCity PRIVATE diskcity_scene diskcity_view bamboui)
set_source_files_properties(app/main.cpp app/platform_windows.cpp app/platform_linux.cpp PROPERTIES COMPILE_DEFINITIONS
    "DISKCITY_VERSION=\"${DISKCITY_VERSION}\";DISKCITY_RELEASES=\"${DISKCITY_RELEASES}\"")
if(WIN32)
    target_sources(DiskCity PRIVATE app/platform_windows.cpp app/DiskCity.manifest app/DiskCity.rc)
    target_link_libraries(DiskCity PRIVATE user32 shell32 ole32 dwmapi)
else()
    target_sources(DiskCity PRIVATE app/platform_linux.cpp)
    target_link_libraries(DiskCity PRIVATE X11)
    # Все библиотеки лежат в папке lib рядом с программой.
    set_target_properties(DiskCity PROPERTIES INSTALL_RPATH "$ORIGIN/lib")
    install(TARGETS DiskCity diskcity_scene RUNTIME DESTINATION . LIBRARY DESTINATION lib)
    install(DIRECTORY app/assets DESTINATION .)
endif()
# Шрифты и рисунок программы лежат рядом с ней.
file(COPY app/assets DESTINATION "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
if(MSVC)
    target_link_options(DiskCity PRIVATE /ENTRY:mainCRTStartup)
endif()
