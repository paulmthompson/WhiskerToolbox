# CTest wrapper script to execute DataManagerPipelineRunner and assert expected outputs.
# Required variables:
#   RUNNER            - Path to DataManagerPipelineRunner executable
#   CONFIG            - Path to JSON pipeline config
#   OUTPUT_DIR        - Directory cleaned before run and checked for outputs
#   EXPECTED_OUTPUTS  - Semicolon-separated list of filenames expected in OUTPUT_DIR

foreach(var IN ITEMS RUNNER CONFIG OUTPUT_DIR EXPECTED_OUTPUTS)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "Missing required variable: ${var}")
    endif()
endforeach()

file(REMOVE_RECURSE "${OUTPUT_DIR}")
file(MAKE_DIRECTORY "${OUTPUT_DIR}")

execute_process(
    COMMAND "${RUNNER}" "${CONFIG}"
    RESULT_VARIABLE run_result
)

if(NOT run_result EQUAL 0)
    message(FATAL_ERROR "DataManagerPipelineRunner failed with exit code ${run_result}")
endif()

string(REPLACE "," ";" expected_list "${EXPECTED_OUTPUTS}")

foreach(filename IN LISTS expected_list)
    set(out_file "${OUTPUT_DIR}/${filename}")
    if(NOT EXISTS "${out_file}")
        message(FATAL_ERROR "Expected pipeline output file was not created: ${out_file}")
    endif()
    file(STRINGS "${out_file}" lines)
    list(LENGTH lines line_count)
    if(line_count LESS 2)
        message(FATAL_ERROR "Expected header + data rows in ${out_file}, found ${line_count} lines")
    endif()
endforeach()
