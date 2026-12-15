# Generates NeuralyzerVersion.cpp from PROJECT_VERSION and short git HEAD SHA.
# Required variables:
#   SOURCE_DIR          - Repository root directory
#   INPUT_FILE          - Path to NeuralyzerVersion.cpp.in
#   OUTPUT_FILE         - Path to generated NeuralyzerVersion.cpp
#   NEURALYZER_VERSION  - Project version string (from PROJECT_VERSION)

foreach(_req IN ITEMS SOURCE_DIR INPUT_FILE OUTPUT_FILE NEURALYZER_VERSION)
    if(NOT DEFINED ${_req} OR "${${_req}}" STREQUAL "")
        message(FATAL_ERROR "GenerateVersionSource.cmake: missing ${_req}")
    endif()
endforeach()

set(NEURALYZER_GIT_SHA "unknown")

find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
        WORKING_DIRECTORY "${SOURCE_DIR}"
        OUTPUT_VARIABLE _git_sha
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _git_result
    )
    if(_git_result EQUAL 0 AND NOT "${_git_sha}" STREQUAL "")
        set(NEURALYZER_GIT_SHA "${_git_sha}")
    endif()
endif()

get_filename_component(_out_dir "${OUTPUT_FILE}" DIRECTORY)
file(MAKE_DIRECTORY "${_out_dir}")

# configure_file preserves OUTPUT_FILE's timestamp when content is unchanged.
configure_file("${INPUT_FILE}" "${OUTPUT_FILE}" @ONLY)
