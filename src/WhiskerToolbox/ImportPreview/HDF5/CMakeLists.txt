# ImportPreview_HDF5
# Optional HDF5 group/dataset tree explorer & lazy hyperslab preview panel.
# Built only when ENABLE_HDF5 is ON. Links HDF5 C++ bindings PRIVATELY so
# DataImport_Widget and ImportPreview_Core remain completely HDF5-free.

find_package(HDF5 COMPONENTS CXX REQUIRED)

add_library(ImportPreview_HDF5 STATIC
    HDF5DatasetPreviewModel.hpp
    HDF5DatasetPreviewModel.cpp
    HDF5ImportPreviewPanel.hpp
    HDF5ImportPreviewPanel.cpp
)

target_link_libraries(ImportPreview_HDF5
    PUBLIC
        WhiskerToolbox::ImportPreview_Core
    PRIVATE
        Qt6::Gui
)

# Platform-specific HDF5 linking (matching DataManagerHDF5)
if (APPLE)
    target_link_libraries(ImportPreview_HDF5 PRIVATE hdf5::hdf5-static hdf5::hdf5_cpp-static)
else()
    target_link_libraries(ImportPreview_HDF5 PRIVATE hdf5::hdf5-shared hdf5::hdf5_cpp-shared)
endif()

target_include_directories(ImportPreview_HDF5
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

set_target_properties(ImportPreview_HDF5 PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

set_target_compiler_warnings(ImportPreview_HDF5)
add_library(WhiskerToolbox::ImportPreview_HDF5 ALIAS ImportPreview_HDF5)
enable_whiskertoolbox_shared_qt_pch(ImportPreview_HDF5)
