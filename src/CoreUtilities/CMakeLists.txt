find_package(nlohmann_json CONFIG REQUIRED)
find_package(reflectcpp CONFIG REQUIRED)

set(_version_cpp_in "${CMAKE_CURRENT_SOURCE_DIR}/src/NeuralyzerVersion.cpp.in")
set(_version_cpp_out "${CMAKE_CURRENT_BINARY_DIR}/generated/NeuralyzerVersion.cpp")

# Generate once at configure time so the source file always exists for IDEs/generators.
execute_process(
    COMMAND ${CMAKE_COMMAND}
        "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
        "-DINPUT_FILE=${_version_cpp_in}"
        "-DOUTPUT_FILE=${_version_cpp_out}"
        "-DNEURALYZER_VERSION=${PROJECT_VERSION}"
        -P "${CMAKE_SOURCE_DIR}/cmake/GenerateVersionSource.cmake"
    RESULT_VARIABLE _version_gen_result
)
if(NOT _version_gen_result EQUAL 0)
    message(FATAL_ERROR "Failed to generate NeuralyzerVersion.cpp")
endif()

add_custom_target(GenerateNeuralyzerVersion
    COMMAND ${CMAKE_COMMAND}
        "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
        "-DINPUT_FILE=${_version_cpp_in}"
        "-DOUTPUT_FILE=${_version_cpp_out}"
        "-DNEURALYZER_VERSION=${PROJECT_VERSION}"
        -P "${CMAKE_SOURCE_DIR}/cmake/GenerateVersionSource.cmake"
    BYPRODUCTS "${_version_cpp_out}"
    COMMENT "Checking Neuralyzer version and git SHA"
    VERBATIM
)

set_source_files_properties("${_version_cpp_out}" PROPERTIES GENERATED TRUE)

add_library(CoreUtilities STATIC
    include/CoreUtilities/NeuralyzerVersion.hpp
    "${_version_cpp_out}"
    include/CoreUtilities/string_manip.hpp
    include/CoreUtilities/color.hpp
    src/color.cpp
    include/CoreUtilities/ProbeGeometry/ChannelPosition.hpp
    include/CoreUtilities/ProbeGeometry/SwindaleSpikeSorterLoader.hpp
    src/ProbeGeometry/ChannelPosition.cpp
    src/ProbeGeometry/SwindaleSpikeSorterLoader.cpp
)

add_dependencies(CoreUtilities GenerateNeuralyzerVersion)

target_include_directories(CoreUtilities PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>"
)

target_link_libraries(CoreUtilities PUBLIC nlohmann_json::nlohmann_json)
target_link_libraries(CoreUtilities PUBLIC reflectcpp::reflectcpp)

set_target_compiler_warnings(CoreUtilities MANUAL_EXPORT)

set_target_properties(CoreUtilities PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)
