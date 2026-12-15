# Generates NeuralyzerVersion.cpp from PROJECT_VERSION and short git HEAD SHA.
# Required variables:
#   SOURCE_DIR          - Repository root directory
#   INPUT_FILE          - Path to NeuralyzerVersion.cpp.in
#   OUTPUT_FILE         - Path to generated NeuralyzerVersion.cpp
#   NEURALYZER_VERSION  - Project version string (from PROJECT_VERSION)
# Optional variables:
#   DEPFILE             - Path to a Make-style depfile for Ninja incremental tracking

foreach(_req IN ITEMS SOURCE_DIR INPUT_FILE OUTPUT_FILE NEURALYZER_VERSION)
    if(NOT DEFINED ${_req} OR "${${_req}}" STREQUAL "")
        message(FATAL_ERROR "GenerateVersionSource.cmake: missing ${_req}")
    endif()
endforeach()

set(NEURALYZER_GIT_SHA "unknown")
set(_git_dep_paths "")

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

    # Resolve git metadata paths (works for normal repos, worktrees, and submodules)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --git-path HEAD
        WORKING_DIRECTORY "${SOURCE_DIR}"
        OUTPUT_VARIABLE _git_head_rel
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _git_head_res
    )
    if(_git_head_res EQUAL 0 AND NOT "${_git_head_rel}" STREQUAL "")
        get_filename_component(_git_head_abs "${_git_head_rel}" ABSOLUTE BASE_DIR "${SOURCE_DIR}")
        if(EXISTS "${_git_head_abs}")
            list(APPEND _git_dep_paths "${_git_head_abs}")
            file(STRINGS "${_git_head_abs}" _head_lines LIMIT_COUNT 1)
            if(_head_lines MATCHES "^ref:[ \t]*(.+)$")
                set(_ref_name "${CMAKE_MATCH_1}")
                execute_process(
                    COMMAND "${GIT_EXECUTABLE}" rev-parse --git-path "${_ref_name}"
                    WORKING_DIRECTORY "${SOURCE_DIR}"
                    OUTPUT_VARIABLE _git_ref_rel
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET
                    RESULT_VARIABLE _git_ref_res
                )
                if(_git_ref_res EQUAL 0 AND NOT "${_git_ref_rel}" STREQUAL "")
                    get_filename_component(_git_ref_abs "${_git_ref_rel}" ABSOLUTE BASE_DIR "${SOURCE_DIR}")
                    if(EXISTS "${_git_ref_abs}")
                        list(APPEND _git_dep_paths "${_git_ref_abs}")
                    endif()
                endif()
            endif()
        endif()
    endif()

    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --git-path packed-refs
        WORKING_DIRECTORY "${SOURCE_DIR}"
        OUTPUT_VARIABLE _git_packed_rel
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _git_packed_res
    )
    if(_git_packed_res EQUAL 0 AND NOT "${_git_packed_rel}" STREQUAL "")
        get_filename_component(_git_packed_abs "${_git_packed_rel}" ABSOLUTE BASE_DIR "${SOURCE_DIR}")
        if(EXISTS "${_git_packed_abs}")
            list(APPEND _git_dep_paths "${_git_packed_abs}")
        endif()
    endif()
endif()

get_filename_component(_out_dir "${OUTPUT_FILE}" DIRECTORY)
file(MAKE_DIRECTORY "${_out_dir}")

# Write content and advance OUTPUT_FILE mtime past input deps (e.g. .git/HEAD on
# same-SHA branch creation) so Ninja never re-runs this step on subsequent builds.
configure_file("${INPUT_FILE}" "${OUTPUT_FILE}" @ONLY)
file(TOUCH "${OUTPUT_FILE}")

if(DEFINED DEPFILE AND NOT "${DEPFILE}" STREQUAL "")
    get_filename_component(_dep_dir "${DEPFILE}" DIRECTORY)
    file(MAKE_DIRECTORY "${_dep_dir}")
    string(REPLACE " " "\\ " _escaped_out "${OUTPUT_FILE}")
    set(_dep_line "${_escaped_out}:")
    foreach(_dep IN LISTS _git_dep_paths)
        string(REPLACE " " "\\ " _escaped_dep "${_dep}")
        set(_dep_line "${_dep_line} ${_escaped_dep}")
    endforeach()
    file(WRITE "${DEPFILE}" "${_dep_line}\n")
endif()
