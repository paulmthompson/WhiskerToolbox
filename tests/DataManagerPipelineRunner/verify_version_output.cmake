# CTest wrapper script to verify DataManagerPipelineRunner --version and --version --json.
# Required variables:
#   RUNNER            - Path to DataManagerPipelineRunner executable
#   EXPECTED_VERSION  - Expected PROJECT_VERSION string

foreach(var IN ITEMS RUNNER EXPECTED_VERSION)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "Missing required variable: ${var}")
    endif()
endforeach()

execute_process(
    COMMAND "${RUNNER}" --version
    RESULT_VARIABLE plain_rc
    OUTPUT_VARIABLE plain_out
    ERROR_VARIABLE plain_err
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT plain_rc EQUAL 0)
    message(FATAL_ERROR "--version failed (${plain_rc}): ${plain_err}")
endif()
string(FIND "${plain_out}" "${EXPECTED_VERSION}" version_pos)
if(version_pos EQUAL -1)
    message(FATAL_ERROR "--version output '${plain_out}' missing expected version '${EXPECTED_VERSION}'")
endif()

execute_process(
    COMMAND "${RUNNER}" --version --json
    RESULT_VARIABLE json_rc
    OUTPUT_VARIABLE json_out
    ERROR_VARIABLE json_err
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT json_rc EQUAL 0)
    message(FATAL_ERROR "--version --json failed (${json_rc}): ${json_err}")
endif()

string(JSON parsed_version ERROR_VARIABLE version_err GET "${json_out}" neuralyzer_version)
if(version_err)
    message(FATAL_ERROR "Failed to read neuralyzer_version from '${json_out}': ${version_err}")
endif()
if(NOT "${parsed_version}" STREQUAL "${EXPECTED_VERSION}")
    message(FATAL_ERROR "Expected neuralyzer_version='${EXPECTED_VERSION}', got '${parsed_version}'")
endif()

string(JSON parsed_sha ERROR_VARIABLE sha_err GET "${json_out}" git_sha)
if(sha_err)
    message(FATAL_ERROR "Failed to read git_sha from '${json_out}': ${sha_err}")
endif()
if("${parsed_sha}" STREQUAL "")
    message(FATAL_ERROR "Expected non-empty git_sha in '${json_out}'")
endif()
