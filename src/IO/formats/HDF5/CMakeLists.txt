find_package(HDF5 COMPONENTS CXX REQUIRED)

find_package(nlohmann_json CONFIG REQUIRED)

# Create DataManagerHDF5 as a static library for HDF5 format loaders and utilities
set(DATAMANAGER_HDF5_SOURCES
    common/hdf5_utilities.hpp
    common/hdf5_utilities.cpp
    hdf5_loaders.hpp
    hdf5_loaders.cpp
    HDF5Loader.hpp
    HDF5Loader.cpp
    HDF5FormatLoader.hpp
    HDF5FormatLoader.cpp
    HDF5_Load_Formats.hpp
    HDF5_Load_Formats_Schema.hpp
    HDF5_Load_Formats_Schema.cpp
    HDF5Init.hpp
    HDF5Init.cpp
    maskdata/Mask_Data_HDF5.hpp
    maskdata/Mask_Data_HDF5.cpp
    maskdata/Mask_Data_HDF5_Schema.hpp
    maskdata/Mask_Data_HDF5_Schema.cpp
)

add_library(DataManagerHDF5 STATIC ${DATAMANAGER_HDF5_SOURCES})

# Set up include directories
target_include_directories(DataManagerHDF5 PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../..>"
    $<INSTALL_INTERFACE:include>
)


# Find and link HDF5
find_package(HDF5 COMPONENTS CXX REQUIRED)

# Link to required libraries
target_link_libraries(DataManagerHDF5 PRIVATE
#    DataManagerIO            # For LoaderRegistry access
    DataManagerIO_Core       # For IFormatLoader interface
    NEURALYZER_GEOMETRY      # CoreGeometry for Point2D
    nlohmann_json::nlohmann_json  # For JSON config parsing
    ParameterSchema
    DataTypeEnum
    WhiskerToolbox::LineData
    WhiskerToolbox::MaskData
    WhiskerToolbox::MediaData
    WhiskerToolbox::DigitalTimeSeries   # For DigitalEventSeries
    WhiskerToolbox::AnalogTimeSeries    # For AnalogTimeSeries
    WhiskerToolbox::TimeFrame           # For identity TimeFrame loading
)

# Platform-specific HDF5 linking
if (APPLE)
    target_link_libraries(DataManagerHDF5 PRIVATE hdf5::hdf5-static hdf5::hdf5_cpp-static)
else()
    target_link_libraries(DataManagerHDF5 PRIVATE hdf5::hdf5-shared hdf5::hdf5_cpp-shared)
endif()

set_target_compiler_warnings(DataManagerHDF5)

# Set properties
set_target_properties(DataManagerHDF5 PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Create alias for consistent naming
add_library(WhiskerToolbox::DataManagerHDF5 ALIAS DataManagerHDF5)
enable_whiskertoolbox_pch(DataManagerHDF5)