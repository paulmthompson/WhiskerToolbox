# CapnProto Plugin CMakeLists.txt

find_package(nlohmann_json CONFIG REQUIRED)

# Find CapnProto - make it conditional
if(ENABLE_CAPNPROTO)
    find_package(CapnProto CONFIG REQUIRED)
else()
    # Create a dummy target so linking doesn't fail
    add_library(DataManagerIO_CapnProto INTERFACE)
    return()
endif()

# Generate CapnProto files
capnp_generate_cpp(CAPNP_SRCS CAPNP_HDRS linedata/line_data.capnp)

set(CAPNPROTO_PLUGIN_SOURCES
    CapnProtoLoader.hpp
    CapnProtoLoader.cpp
    CapnProtoFormatLoader.hpp
    CapnProtoFormatLoader.cpp
    common/Serialization.hpp
    common/Serialization.cpp
    linedata/Line_Data_Binary.hpp
    linedata/Line_Data_Binary.cpp
    linedata/Line_Data_Binary_Schema.hpp
    linedata/Line_Data_Binary_Schema.cpp
    ${CAPNP_SRCS}
    ${CAPNP_HDRS}
)

# Create the CapnProto format static library
add_library(DataManagerIO_CapnProto STATIC ${CAPNPROTO_PLUGIN_SOURCES})

target_include_directories(DataManagerIO_CapnProto PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../..>"  # src/ for IO/core/ headers
    ${CMAKE_CURRENT_BINARY_DIR}  # For generated CapnProto headers
)


target_link_libraries(DataManagerIO_CapnProto PRIVATE
    DataManagerIO_Core        # For IFormatLoader interface
    WhiskerToolbox::LineData  # Link to LineData library instead of accessing headers
    nlohmann_json::nlohmann_json
    NEURALYZER_GEOMETRY
    ParameterSchema
    DataTypeEnum
    spdlog::spdlog_header_only
    CapnProto::capnp
)

set_target_compiler_warnings(DataManagerIO_CapnProto)

set_target_properties(DataManagerIO_CapnProto PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)
enable_whiskertoolbox_pch(DataManagerIO_CapnProto)