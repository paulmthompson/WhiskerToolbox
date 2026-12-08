# ImportPreview_CSV
# Lightweight pure-Qt6 CSV raw-head discovery panel (first ~50 rows, schema-driven column badges).

add_library(ImportPreview_CSV STATIC
    CsvImportPreviewPanel.hpp
    CsvImportPreviewPanel.cpp
)

target_link_libraries(ImportPreview_CSV
    PUBLIC
        WhiskerToolbox::ImportPreview_Core
    PRIVATE
        Qt6::Gui
)

target_include_directories(ImportPreview_CSV
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

set_target_properties(ImportPreview_CSV PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

set_target_compiler_warnings(ImportPreview_CSV)
add_library(WhiskerToolbox::ImportPreview_CSV ALIAS ImportPreview_CSV)
enable_whiskertoolbox_shared_pch(ImportPreview_CSV)
