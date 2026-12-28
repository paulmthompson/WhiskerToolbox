# FFmpeg Video Media Format Loader Plugin

find_package(nlohmann_json CONFIG REQUIRED)

set(DATAMANAGER_FFMPEG_SOURCES
    FFmpegFormatLoader.hpp
    FFmpegFormatLoader.cpp
)

add_library(DataManagerFFmpeg STATIC ${DATAMANAGER_FFMPEG_SOURCES})

target_include_directories(DataManagerFFmpeg PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../..>"
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(DataManagerFFmpeg PRIVATE
    DataManagerIO_Core
    nlohmann_json::nlohmann_json
    ParameterSchema
    DataTypeEnum
    WhiskerToolbox::MediaData
    CoreUtilities
)

set_target_compiler_warnings(DataManagerFFmpeg)

set_target_properties(DataManagerFFmpeg PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_library(WhiskerToolbox::DataManagerFFmpeg ALIAS DataManagerFFmpeg)
enable_whiskertoolbox_pch(DataManagerFFmpeg)
