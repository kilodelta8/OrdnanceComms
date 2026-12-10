##
# @file        CMakeLists.txt
# @brief       Top-level CMake build, dependency resolution, and packaging configuration for OrdnanceComms.
# @author      John S. Durham
# @date        2026-12-10
# @version     0.2.0-alpha
# @copyright   GNU General Public License v3.0 (GPL-3.0)
# @details     Compiles modern C++20 ordnance_comms_core, ordnance-comms (Dear ImGui GUI + FTXUI TUI
#              + CLI + daemon), and unit/integration tests with strict -Wall -Wextra -Wpedantic flags
#              across Ubuntu Linux (x86_64/arm64) and macOS with offline vendor cache support.
##

cmake_minimum_required(VERSION 3.20)
project(OrdnanceComms
    VERSION 0.2.0
    DESCRIPTION "OrdnanceOS Unified Multi-Transport Tactical Messaging & PACE Router"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
endif()

option(ORDNANCE_ENABLE_GUI "Build Dear ImGui + SDL2 desktop interface" ON)
option(ORDNANCE_ENABLE_TUI "Build FTXUI terminal interface" ON)
option(ORDNANCE_BUILD_TESTS "Build unit and integration tests" ON)
set(ORDNANCE_VENDOR_DIR "${CMAKE_SOURCE_DIR}/vendor" CACHE PATH "Offline vendor cache directory for FetchContent dependencies")

include(GNUInstallDirs)
include(FetchContent)
include(CTest)

function(ordnance_declare_dep name repo tag)
    set(local_dir "${ORDNANCE_VENDOR_DIR}/${name}")
    if(EXISTS "${local_dir}")
        message(STATUS "[OrdnanceComms] Using offline vendor cache for ${name}: ${local_dir}")
        FetchContent_Declare(${name} SOURCE_DIR "${local_dir}")
    else()
        FetchContent_Declare(${name}
            GIT_REPOSITORY "${repo}"
            GIT_TAG "${tag}"
            GIT_SHALLOW TRUE
        )
    endif()
endfunction()

# ---------------------------------------------------------------------------
# System Dependencies: Threads, SQLite3, ZeroMQ, OpenGL, SDL2
# ---------------------------------------------------------------------------
find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)

if(APPLE)
    foreach(_brew_sqlite "/opt/homebrew/opt/sqlite" "/usr/local/opt/sqlite")
        if(EXISTS "${_brew_sqlite}")
            list(PREPEND CMAKE_PREFIX_PATH "${_brew_sqlite}")
        endif()
    endforeach()
endif()

set(ORDNANCE_SQLITE_TARGET "")
find_package(SQLite3 QUIET)
if(SQLite3_FOUND)
    set(ORDNANCE_SQLITE_TARGET SQLite::SQLite3)
elseif(PkgConfig_FOUND)
    pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
    set(ORDNANCE_SQLITE_TARGET PkgConfig::SQLITE3)
else()
    find_package(SQLite3 REQUIRED)
    set(ORDNANCE_SQLITE_TARGET SQLite::SQLite3)
endif()

set(ORDNANCE_ZMQ_TARGET "")
if(PkgConfig_FOUND)
    pkg_check_modules(LIBZMQ IMPORTED_TARGET libzmq)
    if(LIBZMQ_FOUND)
        set(ORDNANCE_ZMQ_TARGET PkgConfig::LIBZMQ)
        message(STATUS "[OrdnanceComms] Found system libzmq via pkg-config (${LIBZMQ_VERSION})")
    endif()
endif()

if(NOT ORDNANCE_ZMQ_TARGET)
    find_package(ZeroMQ QUIET)
    if(ZeroMQ_FOUND)
        if(TARGET libzmq)
            set(ORDNANCE_ZMQ_TARGET libzmq)
        elseif(TARGET libzmq-static)
            set(ORDNANCE_ZMQ_TARGET libzmq-static)
        endif()
    endif()
endif()

if(NOT ORDNANCE_ZMQ_TARGET)
    message(STATUS "[OrdnanceComms] System libzmq not found — fetching libzmq via FetchContent")
    set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(ZMQ_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(WITH_PERF_TOOL OFF CACHE BOOL "" FORCE)
    set(WITH_DOCS OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(ENABLE_CPACK OFF CACHE BOOL "" FORCE)
    set(ENABLE_DRAFTS OFF CACHE BOOL "" FORCE)
    set(WITH_LIBSODIUM OFF CACHE BOOL "" FORCE)
    set(ENABLE_CURVE OFF CACHE BOOL "" FORCE)
    ordnance_declare_dep(libzmq https://github.com/zeromq/libzmq.git v4.3.5)
    FetchContent_MakeAvailable(libzmq)
    set(ORDNANCE_ZMQ_TARGET libzmq-static)
endif()

# ---------------------------------------------------------------------------
# Header-only / FetchContent Dependencies: nlohmann_json & tomlplusplus
# ---------------------------------------------------------------------------
find_package(nlohmann_json 3.11 QUIET)
if(NOT nlohmann_json_FOUND)
    set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
    set(JSON_Install OFF CACHE BOOL "" FORCE)
    ordnance_declare_dep(nlohmann_json https://github.com/nlohmann/json.git v3.11.3)
    FetchContent_MakeAvailable(nlohmann_json)
endif()

find_package(tomlplusplus QUIET)
if(NOT tomlplusplus_FOUND)
    set(TOML_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(TOML_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(TOML_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    ordnance_declare_dep(tomlplusplus https://github.com/marzer/tomlplusplus.git v3.4.0)
    FetchContent_MakeAvailable(tomlplusplus)
endif()

# ---------------------------------------------------------------------------
# TUI Dependency: FTXUI
# ---------------------------------------------------------------------------
if(ORDNANCE_ENABLE_TUI)
    set(FTXUI_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(FTXUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(FTXUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(FTXUI_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    ordnance_declare_dep(ftxui https://github.com/ArthurSonzogni/FTXUI.git v5.0.0)
    FetchContent_MakeAvailable(ftxui)
endif()

# ---------------------------------------------------------------------------
# GUI Dependencies: SDL2 + OpenGL + Dear ImGui
# ---------------------------------------------------------------------------
if(ORDNANCE_ENABLE_GUI)
    set(OpenGL_GL_PREFERENCE GLVND)
    find_package(OpenGL REQUIRED)

    set(ORDNANCE_SDL2_TARGET "")
    find_package(SDL2 QUIET)
    if(SDL2_FOUND)
        if(TARGET SDL2::SDL2)
            set(ORDNANCE_SDL2_TARGET SDL2::SDL2)
        elseif(TARGET SDL2::SDL2-static)
            set(ORDNANCE_SDL2_TARGET SDL2::SDL2-static)
        endif()
    endif()

    if(NOT ORDNANCE_SDL2_TARGET AND PkgConfig_FOUND)
        pkg_check_modules(SDL2_PKG IMPORTED_TARGET sdl2)
        if(SDL2_PKG_FOUND)
            set(ORDNANCE_SDL2_TARGET PkgConfig::SDL2_PKG)
        endif()
    endif()

    if(NOT ORDNANCE_SDL2_TARGET)
        message(STATUS "[OrdnanceComms] System SDL2 not found — fetching SDL2 via FetchContent")
        set(SDL_TEST OFF CACHE BOOL "" FORCE)
        set(SDL_TESTS OFF CACHE BOOL "" FORCE)
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
        set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
        ordnance_declare_dep(SDL2 https://github.com/libsdl-org/SDL.git release-2.30.9)
        FetchContent_MakeAvailable(SDL2)
        if(TARGET SDL2::SDL2-static)
            set(ORDNANCE_SDL2_TARGET SDL2::SDL2-static)
        else()
            set(ORDNANCE_SDL2_TARGET SDL2-static)
        endif()
    endif()

    ordnance_declare_dep(imgui https://github.com/ocornut/imgui.git v1.91.5)
    FetchContent_MakeAvailable(imgui)

    add_library(ordnance_imgui STATIC
        "${imgui_SOURCE_DIR}/imgui.cpp"
        "${imgui_SOURCE_DIR}/imgui_draw.cpp"
        "${imgui_SOURCE_DIR}/imgui_tables.cpp"
        "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp"
    )
    target_include_directories(ordnance_imgui PUBLIC
        "${imgui_SOURCE_DIR}"
        "${imgui_SOURCE_DIR}/backends"
    )
    target_link_libraries(ordnance_imgui PUBLIC
        ${ORDNANCE_SDL2_TARGET}
        OpenGL::GL
    )
    if(APPLE)
        target_compile_definitions(ordnance_imgui PUBLIC GL_SILENCE_DEPRECATION)
    endif()
endif()

# ---------------------------------------------------------------------------
# Strict Compiler Warnings
# ---------------------------------------------------------------------------
add_library(ordnance_warnings INTERFACE)
target_compile_options(ordnance_warnings INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>
)

# ---------------------------------------------------------------------------
# Core Library: ordnance_comms_core
# ---------------------------------------------------------------------------
add_library(ordnance_comms_core STATIC
    src/core/Config.cpp
    src/core/EmconGuard.cpp
    src/core/Message.cpp
    src/core/PaceRouter.cpp
    src/core/Storage.cpp
    src/hal/PosixSerialPort.cpp
    src/ipc/OrdnancedClient.cpp
    src/protocol/BrevityCodec.cpp
    src/transports/MeshtasticTransport.cpp
    src/transports/MeshCoreTransport.cpp
    src/transports/IpManetTransport.cpp
    src/transports/KiloCwTransport.cpp
)

target_include_directories(ordnance_comms_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_definitions(ordnance_comms_core PUBLIC
    ORDNANCE_COMMS_VERSION="${PROJECT_VERSION}-alpha"
)

target_link_libraries(ordnance_comms_core PUBLIC
    Threads::Threads
    ${ORDNANCE_SQLITE_TARGET}
    ${ORDNANCE_ZMQ_TARGET}
    nlohmann_json::nlohmann_json
    tomlplusplus::tomlplusplus
)
target_link_libraries(ordnance_comms_core PRIVATE ordnance_warnings)

# ---------------------------------------------------------------------------
# Main Executable: ordnance-comms
# ---------------------------------------------------------------------------
add_executable(ordnance-comms
    src/main.cpp
    src/ui/TuiApp.cpp
    src/ui/GuiApp.cpp
)
target_link_libraries(ordnance-comms PRIVATE
    ordnance_comms_core
    ordnance_warnings
)

if(ORDNANCE_ENABLE_TUI)
    target_compile_definitions(ordnance-comms PRIVATE ORDNANCE_HAS_TUI=1)
    target_link_libraries(ordnance-comms PRIVATE
        ftxui::screen
        ftxui::dom
        ftxui::component
    )
endif()

if(ORDNANCE_ENABLE_GUI)
    target_compile_definitions(ordnance-comms PRIVATE ORDNANCE_HAS_GUI=1)
    if(APPLE)
        target_compile_definitions(ordnance-comms PRIVATE GL_SILENCE_DEPRECATION)
    endif()
    target_link_libraries(ordnance-comms PRIVATE
        ordnance_imgui
        ${ORDNANCE_SDL2_TARGET}
        OpenGL::GL
    )
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(ORDNANCE_BUILD_TESTS AND BUILD_TESTING)
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Install Rules
# ---------------------------------------------------------------------------
install(TARGETS ordnance-comms
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(FILES config/comms.example.toml
    DESTINATION /etc/ordnance
    RENAME comms.toml
)

install(FILES assets/ordnance-comms.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
)

foreach(_icon_sz 16 24 32 48 64 128 256 512)
    install(FILES "assets/icons/hicolor/${_icon_sz}x${_icon_sz}/apps/ordnance-comms.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_icon_sz}x${_icon_sz}/apps"
    )
endforeach()

install(FILES assets/icons/ordnance-comms.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
)

install(FILES assets/icons/ordnance-comms.png
    DESTINATION ${CMAKE_INSTALL_DATADIR}/pixmaps
)

if(APPLE)
    install(FILES assets/macos/OrdnanceComms.icns assets/macos/Info.plist
        DESTINATION ${CMAKE_INSTALL_DATADIR}/ordnance-comms
    )
endif()

install(FILES config/ordnance-comms.service
    DESTINATION /lib/systemd/system
)
