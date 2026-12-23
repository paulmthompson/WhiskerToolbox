find_package(Arrow CONFIG REQUIRED)
find_package(Parquet CONFIG REQUIRED)

set(DATAMANAGER_PARQUET_SOURCES
    ParquetCompression.hpp
    ParquetFormatLoader.hpp
    ParquetFormatLoader.cpp
    common/ParquetTableIO.hpp
    common/ParquetTableIO.cpp
    analogtimeseries/Analog_Time_Series_Parquet.hpp
    analogtimeseries/Analog_Time_Series_Parquet.cpp
    analogtimeseries/Analog_Time_Series_Parquet_Schema.hpp
    analogtimeseries/Analog_Time_Series_Parquet_Schema.cpp
    points/Point_Data_Parquet.hpp
    points/Point_Data_Parquet.cpp
    points/Point_Data_Parquet_Schema.hpp
    points/Point_Data_Parquet_Schema.cpp
    tensors/Tensor_Data_Parquet.hpp
    tensors/Tensor_Data_Parquet.cpp
    tensors/Tensor_Data_Parquet_Schema.hpp
    tensors/Tensor_Data_Parquet_Schema.cpp
)

add_library(DataManagerIO_Parquet STATIC ${DATAMANAGER_PARQUET_SOURCES})

target_include_directories(DataManagerIO_Parquet PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../..>"
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(DataManagerIO_Parquet PRIVATE
    DataManagerIO_Core
    ParameterSchema
    DataTypeEnum
    AnalogTimeSeries
    PointData
    TensorData
)

# Platform/triplet-specific Arrow + Parquet linking:
#   - macOS (arm64-osx / x64-osx) static triplets expose Arrow::arrow_static + Parquet::parquet_static
#   - Windows (x64-windows) and Linux (x64-linux-dynamic) expose Arrow::arrow_shared + Parquet::parquet_shared
if(APPLE)
    target_link_libraries(DataManagerIO_Parquet PRIVATE
        Arrow::arrow_static
        Parquet::parquet_static
    )
elseif(TARGET Arrow::arrow_shared AND TARGET Parquet::parquet_shared)
    target_link_libraries(DataManagerIO_Parquet PRIVATE
        Arrow::arrow_shared
        Parquet::parquet_shared
    )
else()
    target_link_libraries(DataManagerIO_Parquet PRIVATE
        Arrow::arrow_static
        Parquet::parquet_static
    )
endif()

set_target_compiler_warnings(DataManagerIO_Parquet)

set_target_properties(DataManagerIO_Parquet PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_library(WhiskerToolbox::DataManagerIO_Parquet ALIAS DataManagerIO_Parquet)
enable_whiskertoolbox_pch(DataManagerIO_Parquet)
