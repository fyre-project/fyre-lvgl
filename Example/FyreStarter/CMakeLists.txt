cmake_minimum_required(VERSION 3.24)

project(fyre_lvgl_starter
    VERSION 0.1.0
    DESCRIPTION "Minimal standalone Fyre LVGL 9 starter app (Layer 2 only — zero privacy modules)"
    LANGUAGES C CXX ASM
)

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Disable subproject tests when building the standalone starter
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)

add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.." "${CMAKE_CURRENT_BINARY_DIR}/fyre_lvgl_root" EXCLUDE_FROM_ALL)

add_executable(FyreStarter
    main.cpp
)

# Proves clean Layer-2-only linkage (`fyre::lvgl` — NO showcase kit, NO privacy modules!)
target_link_libraries(FyreStarter
    PRIVATE
        fyre::lvgl
        fyre_compile_options
)
