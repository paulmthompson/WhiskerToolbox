# Numpy Plugin CMakeLists.txt

find_package(nlohmann_json CONFIG REQUIRED)

# Create DataManagerNumpy as a static library for numpy loading and saving
set(DATAMANAGER_NUMPY_SOURCES
    NumpyLoader.hpp
    NumpyLoader.cpp
    NumpyFormatLoader.hpp
    NumpyFormatLoader.cpp
    tensordata/Tensor_Data_numpy.hpp
    tensordata/Tensor_Data_numpy.cpp
    tensordata/Tensor_Data_numpy_Schema.hpp
    tensordata/Tensor_Data_numpy_Schema.cpp
)


add_library(DataManagerNumpy STATIC ${DATAMANAGER_NUMPY_SOURCES})

# Set up include directories
target_include_directories(DataManagerNumpy PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../..>"
    $<INSTALL_INTERFACE:include>
)
target_include_directories(DataManagerNumpy SYSTEM PRIVATE
    "${npy_SOURCE_DIR}/include"  # For libnpy header-only library
)


# Link to required libraries
target_link_libraries(DataManagerNumpy PRIVATE
    DataManagerIO_Core        # For IFormatLoader interface
    nlohmann_json::nlohmann_json  # For JSON config parsing
    WhiskerToolbox::TensorData    # For TensorData
    DataTypeEnum
    ParameterSchema               # For ParameterUIHints
)

set_target_compiler_warnings(DataManagerNumpy)

# Set properties
set_target_properties(DataManagerNumpy PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Create alias for consistent naming
add_library(WhiskerToolbox::DataManagerNumpy ALIAS DataManagerNumpy)
enable_whiskertoolbox_pch(DataManagerNumpy)