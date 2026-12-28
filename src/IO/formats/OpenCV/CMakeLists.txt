find_package(nlohmann_json CONFIG REQUIRED)

find_package(OpenCV CONFIG REQUIRED)

# Create DataManagerOpenCV as a static library for OpenCV format loaders and utilities
set(DATAMANAGER_OPENCV_SOURCES
    OpenCVLoader.hpp
    OpenCVLoader.cpp
    OpenCVFormatLoader.hpp
    OpenCVFormatLoader.cpp
    OpenCVInit.hpp
    OpenCVInit.cpp
    maskdata/Mask_Data_Image.hpp
    maskdata/Mask_Data_Image.cpp
    maskdata/Mask_Data_Image_Schema.hpp
    maskdata/Mask_Data_Image_Schema.cpp
    mediadata/Media_Data_Image.hpp
    mediadata/Media_Data_Image.cpp
    mediadata/Media_Data_Image_Schema.hpp
    mediadata/Media_Data_Image_Schema.cpp
)

add_library(DataManagerOpenCV STATIC ${DATAMANAGER_OPENCV_SOURCES})

target_include_directories(DataManagerOpenCV PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../..>"
    $<INSTALL_INTERFACE:include>
)


find_package(OpenCV CONFIG REQUIRED)

# Link to required libraries
target_link_libraries(DataManagerOpenCV PRIVATE
 #   DataManagerIO            # For LoaderRegistry access
    DataManagerIO_Core       # For IFormatLoader interface
    NEURALYZER_GEOMETRY      # CoreGeometry for Point2D
    nlohmann_json::nlohmann_json  # For JSON config parsing
    ParameterSchema
    DataTypeEnum
    WhiskerToolbox::MaskData
    WhiskerToolbox::MediaData
    opencv_core opencv_imgproc opencv_imgcodecs  # OpenCV components
    spdlog::spdlog
)

target_link_libraries(DataManagerOpenCV PRIVATE CoreUtilities)

set_target_compiler_warnings(DataManagerOpenCV)

# Set properties
set_target_properties(DataManagerOpenCV PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Create alias for consistent naming
add_library(WhiskerToolbox::DataManagerOpenCV ALIAS DataManagerOpenCV)
enable_whiskertoolbox_pch(DataManagerOpenCV)
