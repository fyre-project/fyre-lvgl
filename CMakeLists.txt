cmake_minimum_required(VERSION 3.24)

project(fyre_lvgl
    VERSION 0.1.0
    DESCRIPTION "Fyre Native Client for LVGL 9 (Embedded, IoT, Kiosk, Automotive, Watch & Desktop Simulator)"
    LANGUAGES C CXX ASM
)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(FYRE_LVGL_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

include(CTest)
enable_testing()
include(FetchContent)

# Strict warning flags applied ONLY to Fyre targets (never third-party LVGL)
if(NOT TARGET fyre_compile_options)
    add_library(fyre_compile_options INTERFACE)
    target_compile_features(fyre_compile_options INTERFACE cxx_std_20)
    if(MSVC)
        target_compile_options(fyre_compile_options INTERFACE /W4 /permissive-)
    else()
        target_compile_options(fyre_compile_options INTERFACE -Wall -Wextra -Wpedantic)
    endif()
endif()

# SDL2 desktop simulator driver (optional on bare-metal MCU; enabled on host OS when found)
option(FYRE_LVGL_ENABLE_SDL "Enable LVGL SDL2 display/input driver" ON)
set(_fyre_sdl_compile_def 0)
if(FYRE_LVGL_ENABLE_SDL)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SDL2 QUIET IMPORTED_TARGET sdl2)
    endif()
    if(NOT TARGET PkgConfig::SDL2)
        find_package(SDL2 QUIET)
    endif()
    if(TARGET PkgConfig::SDL2 OR SDL2_FOUND)
        set(_fyre_sdl_compile_def 1)
    endif()
endif()

# Fetch or reuse LVGL v9.6.0
if(NOT TARGET lvgl)
    set(LV_BUILD_CONF_PATH "${FYRE_LVGL_ROOT_DIR}/third_party/lvgl_conf/lv_conf.h" CACHE PATH "" FORCE)
    set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
    set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(CONFIG_LV_USE_THORVG OFF CACHE BOOL "" FORCE)
    set(LV_BUILD_INSTALL OFF CACHE BOOL "" FORCE)

    if(EXISTS "${FYRE_LVGL_ROOT_DIR}/.deps/lvgl/CMakeLists.txt")
        set(FETCHCONTENT_SOURCE_DIR_LVGL "${FYRE_LVGL_ROOT_DIR}/.deps/lvgl" CACHE PATH "" FORCE)
    endif()

    FetchContent_Declare(
        lvgl
        GIT_REPOSITORY https://github.com/lvgl/lvgl.git
        GIT_TAG        v9.6.0
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(lvgl)

    # Silence third-party LVGL compiler warnings while enforcing strict warnings on Fyre code
    if(NOT MSVC)
        target_compile_options(lvgl PRIVATE -w)
    endif()
    target_compile_definitions(lvgl PUBLIC FYRE_LVGL_USE_SDL=${_fyre_sdl_compile_def})
    if(_fyre_sdl_compile_def)
        if(TARGET PkgConfig::SDL2)
            target_link_libraries(lvgl PUBLIC PkgConfig::SDL2)
        elseif(TARGET SDL2::SDL2)
            target_link_libraries(lvgl PUBLIC SDL2::SDL2)
        else()
            target_include_directories(lvgl SYSTEM PUBLIC ${SDL2_INCLUDE_DIRS})
            target_link_libraries(lvgl PUBLIC ${SDL2_LIBRARIES})
        endif()
    endif()

    # Wrapper exposing LVGL headers as SYSTEM so -Wpedantic on C++20 Fyre code stays warning-free
    add_library(fyre_lvgl_sdk INTERFACE)
    get_target_property(_lvgl_inc lvgl INTERFACE_INCLUDE_DIRECTORIES)
    if(_lvgl_inc)
        target_include_directories(fyre_lvgl_sdk SYSTEM INTERFACE ${_lvgl_inc})
    endif()
    target_include_directories(fyre_lvgl_sdk SYSTEM INTERFACE
        "${lvgl_SOURCE_DIR}"
        "${lvgl_SOURCE_DIR}/src"
        "${FYRE_LVGL_ROOT_DIR}/third_party/lvgl_conf"
    )
    target_link_libraries(fyre_lvgl_sdk INTERFACE lvgl)
endif()

# Layer 1: fyre-bridge
add_subdirectory(libs/fyre-bridge)

# Layer 2: fyre-lvgl core native runtime
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-lvgl/CMakeLists.txt")
    add_subdirectory(libs/fyre-lvgl)
endif()

# Header-only capability protocol target so Layer-3 opt-in modules don't cause duplicate libfyre_lvgl.a links
if(NOT TARGET fyre_capability_api)
    add_library(fyre_capability_api INTERFACE)
    target_include_directories(fyre_capability_api INTERFACE
        "${FYRE_LVGL_ROOT_DIR}/libs/fyre-lvgl/include"
    )
    target_compile_features(fyre_capability_api INTERFACE cxx_std_20)
endif()

# Layer 3: Privacy-isolated opt-in capability modules (NEVER linked into Layer 2 / Showcase / Starter)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-location/CMakeLists.txt")
    add_subdirectory(libs/fyre-location)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-motion/CMakeLists.txt")
    add_subdirectory(libs/fyre-motion)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-notifications/CMakeLists.txt")
    add_subdirectory(libs/fyre-notifications)
endif()

# Layer 4: Showcase kit & app
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-showcase-kit/CMakeLists.txt")
    add_subdirectory(libs/fyre-showcase-kit)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app/CMakeLists.txt")
    add_subdirectory(app)
endif()

# Isolated opt-in capability test target (links Layer 3 ONLY in this dedicated test executable)
if(BUILD_TESTING
   AND TARGET fyre_lvgl
   AND TARGET fyre_location
   AND TARGET fyre_motion
   AND TARGET fyre_notifications
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-lvgl/tests/fyre_capabilities_tests.cpp")
    add_executable(fyre_capabilities_tests
        libs/fyre-lvgl/tests/fyre_capabilities_tests.cpp
    )
    target_link_libraries(fyre_capabilities_tests
        PRIVATE
            fyre::lvgl
            fyre::location
            fyre::motion
            fyre::notifications
            fyre_compile_options
    )
    add_test(NAME fyre_capabilities_tests COMMAND fyre_capabilities_tests)
endif()
