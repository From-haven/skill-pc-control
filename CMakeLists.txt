cmake_minimum_required(VERSION 3.20)
project(pc_control VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)

# nlohmann_json: use system package/header if available, otherwise FetchContent automatically
find_package(nlohmann_json CONFIG QUIET)
if(NOT nlohmann_json_FOUND AND NOT EXISTS "/usr/include/nlohmann/json.hpp")
    include(FetchContent)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

set(CORE_SOURCES
    src/main.cpp
    src/core/image_codec.cpp
    src/core/som_annotator.cpp
    src/core/safety.cpp
    src/mcp/mcp_server.cpp
    src/tools/computer_controller.cpp
)

if(WIN32)
    list(APPEND CORE_SOURCES
        src/platform/windows/win_wm.cpp
        src/platform/windows/win_screen.cpp
        src/platform/windows/win_input.cpp
        src/platform/windows/win_uia.cpp
        src/platform/windows/win_platform.cpp
    )
elseif(APPLE)
    list(APPEND CORE_SOURCES
        src/platform/macos/mac_wm.cpp
        src/platform/macos/mac_screen.cpp
        src/platform/macos/mac_input.cpp
        src/platform/macos/mac_ax.cpp
        src/platform/macos/mac_platform.cpp
    )
elseif(UNIX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ATSPI REQUIRED atspi-2)
    pkg_check_modules(DBUS REQUIRED dbus-1)
    pkg_check_modules(GLIB REQUIRED glib-2.0)
    pkg_check_modules(GOBJECT REQUIRED gobject-2.0)
    pkg_check_modules(GIO REQUIRED gio-2.0)

    list(APPEND CORE_SOURCES
        src/platform/linux/linux_exec.cpp
        src/platform/linux/linux_wm.cpp
        src/platform/linux/atspi_tree.cpp
        src/platform/linux/linux_screen.cpp
        src/platform/linux/linux_input.cpp
        src/platform/linux/linux_platform.cpp
    )
else()
    message(FATAL_ERROR "Unsupported operating system.")
endif()

add_executable(pc-control ${CORE_SOURCES})

target_include_directories(pc-control PRIVATE
    ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/third_party
)

target_link_libraries(pc-control PRIVATE Threads::Threads)

if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(pc-control PRIVATE nlohmann_json::nlohmann_json)
endif()

if(WIN32)
    target_compile_definitions(pc-control PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(pc-control PRIVATE user32 gdi32 ole32 oleaut32 shell32 uiautomationcore)
    if(MSVC)
        target_compile_options(pc-control PRIVATE /O2 /W3 /utf-8)
    else()
        target_compile_options(pc-control PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
    endif()
elseif(APPLE)
    find_library(APP_SERVICES ApplicationServices REQUIRED)
    find_library(CORE_GRAPHICS CoreGraphics REQUIRED)
    find_library(CORE_FOUNDATION CoreFoundation REQUIRED)
    target_link_libraries(pc-control PRIVATE ${APP_SERVICES} ${CORE_GRAPHICS} ${CORE_FOUNDATION})
    target_compile_options(pc-control PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
elseif(UNIX)
    target_include_directories(pc-control PRIVATE
        ${ATSPI_INCLUDE_DIRS}
        ${DBUS_INCLUDE_DIRS}
        ${GLIB_INCLUDE_DIRS}
        ${GIO_INCLUDE_DIRS}
    )
    target_link_libraries(pc-control PRIVATE
        ${ATSPI_LIBRARIES}
        ${DBUS_LIBRARIES}
        ${GLIB_LIBRARIES}
        ${GOBJECT_LIBRARIES}
        ${GIO_LIBRARIES}
    )
    target_compile_options(pc-control PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
endif()
