add_library(fyre_lvgl STATIC
    include/fyre/lvgl/runtime.h
    include/fyre/lvgl/profile.h
    include/fyre/lvgl/diagnostics.h
    include/fyre/lvgl/safe_attributes.h
    include/fyre/lvgl/modifier_parser.h
    include/fyre/lvgl/capabilities.h
    include/fyre/lvgl/element_registry.h
    include/fyre/lvgl/node_store.h
    include/fyre/lvgl/lifecycle.h
    include/fyre/lvgl/navigation.h
    include/fyre/lvgl/font_registry.h
    include/fyre/lvgl/image_loader.h
    include/fyre/lvgl/aria_focus.h
    include/fyre/lvgl/lvgl_reconciler.h
    include/fyre/lvgl/tab_session.h
    include/fyre/lvgl/engine.h
    include/fyre/lvgl/devtools.h
    src/profile.cpp
    src/diagnostics.cpp
    src/safe_attributes.cpp
    src/modifier_parser.cpp
    src/capabilities.cpp
    src/element_registry.cpp
    src/lifecycle.cpp
    src/navigation.cpp
    src/font_registry.cpp
    src/image_loader.cpp
    src/aria_focus.cpp
    src/lvgl_reconciler.cpp
    src/lvgl_modifiers.cpp
    src/tab_session.cpp
    src/engine.cpp
    src/devtools.cpp
)

add_library(fyre::lvgl ALIAS fyre_lvgl)

set_target_properties(fyre_lvgl PROPERTIES
    EXPORT_NAME lvgl
    OUTPUT_NAME fyre_lvgl
    VERSION ${PROJECT_VERSION}
)

target_include_directories(fyre_lvgl
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(fyre_lvgl PUBLIC cxx_std_20)

# Strictly Layer 2 -> Layer 1 + LVGL SDK ONLY (NEVER links Layer 3 privacy modules!)
target_link_libraries(fyre_lvgl
    PUBLIC
        fyre::bridge
        fyre_lvgl_sdk
    PRIVATE
        $<BUILD_INTERFACE:fyre_compile_options>
)

if(BUILD_TESTING AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/fyre_lvgl_tests.cpp")
    add_executable(fyre_lvgl_tests
        tests/fyre_lvgl_tests.cpp
    )

    target_link_libraries(fyre_lvgl_tests
        PRIVATE
            fyre::lvgl
            fyre_compile_options
    )
    target_compile_definitions(fyre_lvgl_tests
        PRIVATE
            FYRE_LVGL_ASSET_DIR="${FYRE_LVGL_ROOT_DIR}/app/assets"
    )

    add_test(NAME fyre_lvgl_tests COMMAND fyre_lvgl_tests)
endif()
