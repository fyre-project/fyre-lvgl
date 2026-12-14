cmake_minimum_required(VERSION 3.24)

project(fyre_lvgl
    VERSION 0.3.0
    DESCRIPTION "Fyre Native Client for LVGL 9 (Embedded Linux / MPU, Kiosk, Automotive, Watch & Desktop Simulator)"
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

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
enable_testing()
include(FetchContent)

option(FYRE_LVGL_INSTALL "Generate CMake install and package config rules for fyre-lvgl" ${PROJECT_IS_TOP_LEVEL})
set(FYRE_TCK_DIR "" CACHE PATH "Optional path to fyre-tck repository for conformance fixtures")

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

# SDL2 desktop simulator driver (optional on headless Linux/MPU; enabled on host OS when found)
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
    set(LV_BUILD_INSTALL ${FYRE_LVGL_INSTALL} CACHE BOOL "" FORCE)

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
    set_target_properties(fyre_lvgl_sdk PROPERTIES EXPORT_NAME lvgl_sdk)
    target_include_directories(fyre_lvgl_sdk SYSTEM INTERFACE
        $<BUILD_INTERFACE:${lvgl_SOURCE_DIR}>
        $<BUILD_INTERFACE:${lvgl_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${FYRE_LVGL_ROOT_DIR}/third_party/lvgl_conf>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/lvgl>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/lvgl/config>
    )
    target_link_libraries(fyre_lvgl_sdk INTERFACE lvgl::lvgl)
endif()

# Layer 1: Shared hardened fyre-bridge-cpp (v0.3.0) over crane-mock v0.3.0
if(NOT TARGET fyre::bridge)
    if(EXISTS "${FYRE_LVGL_ROOT_DIR}/third_party/crane-mock/include/crane_mock.h")
        set(FYRE_CRANE_MOCK_DIR "${FYRE_LVGL_ROOT_DIR}/third_party/crane-mock" CACHE PATH "" FORCE)
    endif()
    set(FYRE_BRIDGE_BUILD_TESTS OFF CACHE BOOL "" FORCE)

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../fyre-bridge-cpp/CMakeLists.txt")
        add_subdirectory(
            "${CMAKE_CURRENT_SOURCE_DIR}/../fyre-bridge-cpp"
            "${CMAKE_BINARY_DIR}/_deps/fyre-bridge-cpp"
        )
    else()
        find_package(fyre-bridge 0.3.0 CONFIG QUIET)
        if(NOT TARGET fyre::bridge)
            FetchContent_Declare(
                fyre_bridge_cpp
                GIT_REPOSITORY https://github.com/fyre-project/fyre-bridge-cpp.git
                GIT_TAG        v0.3.0
                GIT_SHALLOW    TRUE
            )
            FetchContent_MakeAvailable(fyre_bridge_cpp)
        endif()
    endif()
endif()

# Layer 2: fyre-lvgl core native runtime
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-lvgl/CMakeLists.txt")
    add_subdirectory(libs/fyre-lvgl)
endif()

# Header-only capability protocol target so Layer-3 opt-in modules don't cause duplicate libfyre_lvgl.a links
if(NOT TARGET fyre_capability_api)
    add_library(fyre_capability_api INTERFACE)
    set_target_properties(fyre_capability_api PROPERTIES EXPORT_NAME capability_api)
    target_include_directories(fyre_capability_api INTERFACE
        $<BUILD_INTERFACE:${FYRE_LVGL_ROOT_DIR}/libs/fyre-lvgl/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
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

# fyre-tck golden conformance adapter test (loads ${FYRE_TCK_DIR}/fixtures)
if(BUILD_TESTING
   AND TARGET fyre_lvgl
   AND TARGET fyre_location
   AND TARGET fyre_motion
   AND TARGET fyre_notifications
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-lvgl/tests/fyre_lvgl_tck_test.cpp")
    if(FYRE_TCK_DIR)
        set(_fyre_tck_root "${FYRE_TCK_DIR}")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../fyre-tck/fixtures/wire/manifest.json")
        set(_fyre_tck_root "${CMAKE_CURRENT_SOURCE_DIR}/../fyre-tck")
    else()
        set(_fyre_tck_root "")
    endif()

    add_executable(fyre_lvgl_tck_test
        libs/fyre-lvgl/tests/fyre_lvgl_tck_test.cpp
    )
    target_link_libraries(fyre_lvgl_tck_test
        PRIVATE
            fyre::lvgl
            fyre::location
            fyre::motion
            fyre::notifications
            fyre_compile_options
    )
    if(_fyre_tck_root)
        target_compile_definitions(fyre_lvgl_tck_test
            PRIVATE
                FYRE_TCK_DEFAULT_DIR="${_fyre_tck_root}"
        )
    endif()
    add_test(NAME fyre_lvgl_tck_test COMMAND fyre_lvgl_tck_test)
endif()

# ---- CMake Package Install & Export ----------------------------------------
if(FYRE_LVGL_INSTALL AND TARGET fyre_lvgl)
    set(FYRE_LVGL_INSTALLED_USE_SDL ${_fyre_sdl_compile_def})
    set(_fyre_lvgl_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/fyre-lvgl")

    set(_fyre_install_targets fyre_lvgl fyre_lvgl_sdk fyre_capability_api)
    if(TARGET fyre_location)
        list(APPEND _fyre_install_targets fyre_location)
    endif()
    if(TARGET fyre_motion)
        list(APPEND _fyre_install_targets fyre_motion)
    endif()
    if(TARGET fyre_notifications)
        list(APPEND _fyre_install_targets fyre_notifications)
    endif()

    install(TARGETS ${_fyre_install_targets}
        EXPORT fyre-lvglTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )

    install(DIRECTORY "${FYRE_LVGL_ROOT_DIR}/libs/fyre-lvgl/include/"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )
    if(EXISTS "${FYRE_LVGL_ROOT_DIR}/libs/fyre-location/include")
        install(DIRECTORY "${FYRE_LVGL_ROOT_DIR}/libs/fyre-location/include/"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        )
    endif()
    if(EXISTS "${FYRE_LVGL_ROOT_DIR}/libs/fyre-motion/include")
        install(DIRECTORY "${FYRE_LVGL_ROOT_DIR}/libs/fyre-motion/include/"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        )
    endif()
    if(EXISTS "${FYRE_LVGL_ROOT_DIR}/libs/fyre-notifications/include")
        install(DIRECTORY "${FYRE_LVGL_ROOT_DIR}/libs/fyre-notifications/include/"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        )
    endif()

    configure_package_config_file(
        "${FYRE_LVGL_ROOT_DIR}/cmake/fyre-lvglConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/fyre-lvglConfig.cmake"
        INSTALL_DESTINATION "${_fyre_lvgl_cmake_dir}"
    )

    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/fyre-lvglConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY SameMajorVersion
    )

    install(EXPORT fyre-lvglTargets
        FILE fyre-lvglTargets.cmake
        NAMESPACE fyre::
        DESTINATION "${_fyre_lvgl_cmake_dir}"
    )

    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/fyre-lvglConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/fyre-lvglConfigVersion.cmake"
        DESTINATION "${_fyre_lvgl_cmake_dir}"
    )
endif()
