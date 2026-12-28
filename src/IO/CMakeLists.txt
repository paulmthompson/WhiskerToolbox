# IO Plugin System CMakeLists.txt

find_package(nlohmann_json CONFIG REQUIRED)

# ── Interface library for core IO headers shared across format sub-libraries ──
add_library(DataManagerIO_Core INTERFACE)

target_include_directories(DataManagerIO_Core INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/core>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>
)

target_link_libraries(DataManagerIO_Core INTERFACE
    nlohmann_json::nlohmann_json
    DataTypeEnum
    ParameterSchema
)

# Core plugin interface
set(IO_CORE_SOURCES
    core/DataLoader.hpp
    core/IOFormats.hpp
    core/LoaderInfo.hpp
    core/SaverInfo.hpp
    core/AtomicWrite.hpp
    core/AtomicWrite.cpp

    core/LoaderRegistry.hpp
    core/LoaderRegistry.cpp
    core/LoaderRegistration.hpp
    core/LoaderRegistration.cpp

    # Format-centric loaders (unified architecture)
    formats/CSV/CSVLoader.hpp
    formats/CSV/CSVLoader.cpp
    formats/CSV/analogtimeseries/Analog_Time_Series_CSV.hpp
    formats/CSV/analogtimeseries/Analog_Time_Series_CSV.cpp
    formats/CSV/analogtimeseries/Analog_Time_Series_CSV_Schema.hpp
    formats/CSV/analogtimeseries/Analog_Time_Series_CSV_Schema.cpp
    formats/CSV/common/CSV_Loaders.hpp
    formats/CSV/common/CSV_Loaders.cpp
    formats/CSV/digitaltimeseries/Digital_Event_Series_CSV.hpp
    formats/CSV/digitaltimeseries/Digital_Event_Series_CSV.cpp
    formats/CSV/digitaltimeseries/Digital_Event_Series_CSV_Schema.hpp
    formats/CSV/digitaltimeseries/Digital_Event_Series_CSV_Schema.cpp
    formats/CSV/digitaltimeseries/Digital_Interval_Series_CSV.hpp
    formats/CSV/digitaltimeseries/Digital_Interval_Series_CSV.cpp
    formats/CSV/digitaltimeseries/Digital_Interval_Series_CSV_Schema.hpp
    formats/CSV/digitaltimeseries/Digital_Interval_Series_CSV_Schema.cpp
    formats/CSV/digitaltimeseries/MultiColumnBinaryCSV.hpp
    formats/CSV/digitaltimeseries/MultiColumnBinaryCSV.cpp
    formats/CSV/digitaltimeseries/MultiColumnBinaryCSV_Schema.hpp
    formats/CSV/digitaltimeseries/MultiColumnBinaryCSV_Schema.cpp
    formats/Binary/BinaryFormatLoader.hpp
    formats/Binary/BinaryFormatLoader.cpp
    formats/Binary/analogtimeseries/Analog_Time_Series_Binary.hpp
    formats/Binary/analogtimeseries/Analog_Time_Series_Binary.cpp
    formats/Binary/analogtimeseries/Analog_Time_Series_Binary_Schema.hpp
    formats/Binary/analogtimeseries/Analog_Time_Series_Binary_Schema.cpp
    formats/Binary/digitaltimeseries/Binary_Digital_Load_Format.hpp
    formats/Binary/digitaltimeseries/Digital_Event_Series_Binary.hpp
    formats/Binary/digitaltimeseries/Digital_Event_Series_Binary.cpp
    formats/Binary/digitaltimeseries/Digital_Event_Series_Binary_Schema.hpp
    formats/Binary/digitaltimeseries/Digital_Event_Series_Binary_Schema.cpp
    formats/Binary/digitaltimeseries/Digital_Interval_Series_Binary.hpp
    formats/Binary/digitaltimeseries/Digital_Interval_Series_Binary.cpp
    formats/Binary/digitaltimeseries/Digital_Interval_Series_Binary_Schema.hpp
    formats/Binary/digitaltimeseries/Digital_Interval_Series_Binary_Schema.cpp
    formats/Binary/timeframe/Time_Frame_Binary.hpp
    formats/Binary/timeframe/Time_Frame_Binary.cpp
    formats/Binary/timeframe/Time_Frame_Binary_Schema.hpp
    formats/Binary/timeframe/Time_Frame_Binary_Schema.cpp
    formats/Filename/FilenameTimeFrameLoader.hpp
    formats/Filename/FilenameTimeFrameLoader.cpp
    formats/Filename/Filename_Time_Frame_Schema.hpp
    formats/Filename/Filename_Time_Frame_Schema.cpp
    formats/CSV/mask/Mask_Data_CSV.hpp
    formats/CSV/mask/Mask_Data_CSV.cpp
    formats/CSV/mask/Mask_Data_CSV_Schema.hpp
    formats/CSV/mask/Mask_Data_CSV_Schema.cpp
    formats/CSV/points/Point_Data_CSV.hpp
    formats/CSV/points/Point_Data_CSV.cpp
    formats/CSV/points/Point_Data_CSV_Schema.hpp
    formats/CSV/points/Point_Data_CSV_Schema.cpp
    formats/CSV/lines/Line_Data_CSV.hpp
    formats/CSV/lines/Line_Data_CSV.cpp
    formats/CSV/lines/Line_Data_CSV_Schema.hpp
    formats/CSV/lines/Line_Data_CSV_Schema.cpp
    formats/CSV/tensors/Tensor_Data_CSV.hpp
    formats/CSV/tensors/Tensor_Data_CSV.cpp
    formats/CSV/tensors/Tensor_Data_CSV_Schema.hpp
    formats/CSV/tensors/Tensor_Data_CSV_Schema.cpp
)


add_library(DataManagerIO STATIC ${IO_CORE_SOURCES})

target_include_directories(DataManagerIO PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)


target_link_libraries(DataManagerIO PUBLIC
    DataManagerIO_Core
    nlohmann_json::nlohmann_json
    NEURALYZER_GEOMETRY
    ParameterSchema
    DataTypeEnum
    LineData # Needed to populate CSV line data
    PointData # Needed for Point loaders
    MaskData # Needed for Mask RLE CSV loaders
    MediaData # Needed for Media loaders (OpenCV, HDF5, FFmpeg)
    AnalogTimeSeries # Needed for Analog loaders
    DigitalTimeSeries # Needed for Digital loaders
    TensorData # Needed for Tensor CSV loaders
)

target_link_libraries(DataManagerIO PRIVATE CoreUtilities)

# Add subdirectories for specific format plugins
if(ENABLE_HDF5)
    add_subdirectory(formats/HDF5)
    target_compile_definitions(DataManagerIO PUBLIC ENABLE_HDF5)
    target_link_libraries(DataManagerIO PRIVATE DataManagerHDF5)
endif()

if(ENABLE_PARQUET)
    add_subdirectory(formats/Parquet)
    target_compile_definitions(DataManagerIO PUBLIC ENABLE_PARQUET)
    target_link_libraries(DataManagerIO PRIVATE DataManagerIO_Parquet)
endif()

if(ENABLE_CAPNPROTO)
    add_subdirectory(formats/CapnProto)
    target_compile_definitions(DataManagerIO PUBLIC ENABLE_CAPNPROTO)
    target_link_libraries(DataManagerIO PRIVATE DataManagerIO_CapnProto)
endif()

if(ENABLE_OPENCV)
    add_subdirectory(formats/OpenCV)
    target_compile_definitions(DataManagerIO PUBLIC ENABLE_OPENCV)
    target_link_libraries(DataManagerIO PRIVATE DataManagerOpenCV)
endif()

if(ENABLE_FFMPEG)
    add_subdirectory(formats/FFmpeg)
    target_compile_definitions(DataManagerIO PUBLIC ENABLE_FFMPEG)
    target_link_libraries(DataManagerIO PRIVATE DataManagerFFmpeg)
endif()

# Numpy is always available (header-only libnpy fetched via FetchContent)
add_subdirectory(formats/Numpy)
target_link_libraries(DataManagerIO PRIVATE DataManagerNumpy)

option(ENABLE_SPIKE2_SONPY "Enable optional Spike2 import via embedded Python and CED SonPy" ON)

if(ENABLE_SPIKE2_SONPY)
    add_library(DataManagerIO_Spike2SonPy STATIC
        formats/Spike2/Spike2PythonFormatLoader.hpp
        formats/Spike2/Spike2PythonFormatLoader.cpp
        formats/Spike2/Spike2PythonFormatLoader_Schema.hpp
        formats/Spike2/Spike2PythonFormatLoader_Schema.cpp
    )

    target_include_directories(DataManagerIO_Spike2SonPy PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_BINARY_DIR}
    )

    target_link_libraries(DataManagerIO_Spike2SonPy
        PUBLIC
            DataManagerIO_Core
            WhiskerToolbox::PythonRuntime
        PRIVATE
            DataTypeEnum
            ParameterSchema
            AnalogTimeSeries
            DigitalTimeSeries
            TimeFrame
            nlohmann_json::nlohmann_json
    )

   set_target_compiler_warnings(DataManagerIO_Spike2SonPy)

    add_custom_command(TARGET DataManagerIO_Spike2SonPy POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/resources/python
            ${CMAKE_BINARY_DIR}/resources/python
    )

    enable_whiskertoolbox_pch(DataManagerIO_Spike2SonPy)
endif()

set_target_compiler_warnings(DataManagerIO)

set_target_properties(DataManagerIO PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

enable_whiskertoolbox_pch(DataManagerIO)
