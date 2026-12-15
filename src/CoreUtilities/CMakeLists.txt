find_package(nlohmann_json CONFIG REQUIRED)
find_package(reflectcpp CONFIG REQUIRED)

set(_version_cpp_in "${CMAKE_CURRENT_SOURCE_DIR}/src/NeuralyzerVersion.cpp.in")
set(_version_cpp_out "${CMAKE_CURRENT_BINARY_DIR}/generated/NeuralyzerVersion.cpp")
set(_version_depfile "${CMAKE_CURRENT_BINARY_DIR}/generated/NeuralyzerVersion.cpp.d")
set(_version_script "${CMAKE_SOURCE_DIR}/cmake/GenerateVersionSource.cmake")

if(CMAKE_GENERATOR MATCHES "Ninja")
    add_custom_command(
        OUTPUT "${_version_cpp_out}"
        COMMAND ${CMAKE_COMMAND}
            "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
            "-DINPUT_FILE=${_version_cpp_in}"
            "-DOUTPUT_FILE=${_version_cpp_out}"
            "-DNEURALYZER_VERSION=${PROJECT_VERSION}"
            "-DDEPFILE=${_version_depfile}"
            -P "${_version_script}"
        DEPENDS
            "${_version_cpp_in}"
            "${_version_script}"
        DEPFILE "${_version_depfile}"
        COMMENT "Updating Neuralyzer version and git SHA"
        VERBATIM
    )
else()
    set(_version_extra_deps "")
    if(EXISTS "${CMAKE_SOURCE_DIR}/.git/HEAD")
        list(APPEND _version_extra_deps "${CMAKE_SOURCE_DIR}/.git/HEAD")
    endif()
    add_custom_command(
        OUTPUT "${_version_cpp_out}"
        COMMAND ${CMAKE_COMMAND}
            "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
            "-DINPUT_FILE=${_version_cpp_in}"
            "-DOUTPUT_FILE=${_version_cpp_out}"
            "-DNEURALYZER_VERSION=${PROJECT_VERSION}"
            -P "${_version_script}"
        DEPENDS
            "${_version_cpp_in}"
            "${_version_script}"
            ${_version_extra_deps}
        COMMENT "Updating Neuralyzer version and git SHA"
        VERBATIM
    )
endif()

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
