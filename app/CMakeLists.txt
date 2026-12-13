add_executable(FyreLvglShowcase
    main.cpp
)

# Strictly links Layer 4 Showcase Kit -> Layer 2 ONLY (ZERO Layer-3 privacy linkage!)
target_link_libraries(FyreLvglShowcase
    PRIVATE
        fyre::showcase_kit
        fyre_compile_options
)

target_compile_definitions(FyreLvglShowcase
    PRIVATE
        FYRE_LVGL_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
)
