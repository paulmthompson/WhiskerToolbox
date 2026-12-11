# ImportPreview
# Modular embedded preview panel framework for GenericDataImport_Widget.
#
# Architecture:
# - ImportPreview_Core: Zero-external-dependency interface (IImportPreviewPanel)
#   and singleton registry (ImportPreviewRegistry). DataImport_Widget links ONLY
#   ImportPreview_Core so it stays free of HDF5, libnpy, and future format deps.
# - Format preview static libraries (added in Steps 2.3-2.5) implement
#   IImportPreviewPanel with PRIVATE external dependencies.
# - ImportPreview_Registration: Single explicit registerImportPreviewPanels()
#   entry point linking all compiled format preview libraries (no static
#   initializers, no --whole-archive flags, no main.cpp #ifdef clutter).

find_package(Qt6 REQUIRED COMPONENTS Widgets Core)
find_package(nlohmann_json CONFIG REQUIRED)

# ── ImportPreview_Core ──────────────────────────────────────────────────────
add_library(ImportPreview_Core STATIC
    IImportPreviewPanel.hpp
    ImportPreviewRegistry.hpp
    ImportPreviewRegistry.cpp
)

target_link_libraries(ImportPreview_Core
    PUBLIC
        Qt6::Widgets
        Qt6::Core
        DataTypeEnum
        WhiskerToolbox::ParameterSchema
        nlohmann_json::nlohmann_json
)

target_include_directories(ImportPreview_Core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

set_target_properties(ImportPreview_Core PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

set_target_compiler_warnings(ImportPreview_Core)
add_library(WhiskerToolbox::ImportPreview_Core ALIAS ImportPreview_Core)
enable_whiskertoolbox_shared_qt_pch(ImportPreview_Core)

# ── Container Discovery Plugins ─────────────────────────────────────────────
if (ENABLE_HDF5)
    add_subdirectory(HDF5)
endif()

# ── ImportPreview_Registration ──────────────────────────────────────────────
add_library(ImportPreview_Registration STATIC
    ImportPreviewRegistration.hpp
    ImportPreviewRegistration.cpp
)

target_link_libraries(ImportPreview_Registration
    PUBLIC
        WhiskerToolbox::ImportPreview_Core
)

if (ENABLE_HDF5)
    target_link_libraries(ImportPreview_Registration
        PRIVATE
            WhiskerToolbox::ImportPreview_HDF5
    )
    target_compile_definitions(ImportPreview_Registration
        PRIVATE
            ENABLE_HDF5
    )
endif()

target_include_directories(ImportPreview_Registration
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

set_target_properties(ImportPreview_Registration PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

set_target_compiler_warnings(ImportPreview_Registration)
add_library(WhiskerToolbox::ImportPreview_Registration ALIAS ImportPreview_Registration)
enable_whiskertoolbox_shared_qt_pch(ImportPreview_Registration)
