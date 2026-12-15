# CTest wrapper script verifying Step 1.3 CLI flags:
#   --pipeline, --var, --set, --params-file, --output-dir,
#   --emit-resolved-json [path], --allow-unbound-vars, and exit code 2 on bad CLI syntax.
#
# Required variables:
#   RUNNER            - Path to DataManagerPipelineRunner executable
#   TEMPLATE          - Path to parameterized template JSON
#   PARAMS_FILE       - Path to flat JSON params file
#   WORK_DIR          - Scratch directory cleaned before tests
#   EXPECTED_VERSION  - Expected PROJECT_VERSION in provenance

foreach(var IN ITEMS RUNNER TEMPLATE PARAMS_FILE WORK_DIR EXPECTED_VERSION)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "Missing required variable: ${var}")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
set(OUT_DIR "${WORK_DIR}/nested_out")
set(CUSTOM_EMIT "${WORK_DIR}/custom/rendered.json")
set(EXPECTED_FILES
    "base_angle.csv"
    "follicle_xy.csv"
    "curvature.csv"
    "base_angle_4x.csv"
    "curvature_4x.csv"
)

function(assert_csv_outputs dir)
    foreach(filename IN LISTS EXPECTED_FILES)
        set(out_file "${dir}/${filename}")
        if(NOT EXISTS "${out_file}")
            message(FATAL_ERROR "Expected pipeline output file was not created: ${out_file}")
        endif()
        file(STRINGS "${out_file}" lines)
        list(LENGTH lines line_count)
        if(line_count LESS 2)
            message(FATAL_ERROR "Expected header + data rows in ${out_file}, found ${line_count} lines")
        endif()
    endforeach()
endfunction()

# 1. Full execution via --pipeline + --params-file + --var + --set + --output-dir + default --emit-resolved-json
# Note: --set upsampling_factor=4 must override upsampling_factor=99 in PARAMS_FILE.
execute_process(
    COMMAND "${RUNNER}"
        --pipeline "${TEMPLATE}"
        --params-file "${PARAMS_FILE}"
        --var whisker_id=0
        --set upsampling_factor=4
        --output-dir "${OUT_DIR}"
        --emit-resolved-json
    RESULT_VARIABLE rc1
    OUTPUT_VARIABLE out1
    ERROR_VARIABLE err1
)
if(NOT rc1 EQUAL 0)
    message(FATAL_ERROR "Run 1 (--pipeline + --var + --params-file + --output-dir + --emit-resolved-json) failed (${rc1}):\nSTDOUT: ${out1}\nSTDERR: ${err1}")
endif()

assert_csv_outputs("${OUT_DIR}")

set(DEFAULT_EMIT "${OUT_DIR}/resolved_pipeline.json")
if(NOT EXISTS "${DEFAULT_EMIT}")
    message(FATAL_ERROR "Expected default emitted resolved pipeline JSON at ${DEFAULT_EMIT}")
endif()

file(READ "${DEFAULT_EMIT}" emitted_text)
string(JSON prov_ver ERROR_VARIABLE err_ver GET "${emitted_text}" provenance neuralyzer_version)
if(err_ver OR NOT "${prov_ver}" STREQUAL "${EXPECTED_VERSION}")
    message(FATAL_ERROR "Unexpected provenance.neuralyzer_version='${prov_ver}' (err='${err_ver}')")
endif()
string(JSON prov_sha ERROR_VARIABLE err_sha GET "${emitted_text}" provenance git_sha)
if(err_sha OR "${prov_sha}" STREQUAL "")
    message(FATAL_ERROR "Missing provenance.git_sha (err='${err_sha}')")
endif()
string(JSON prov_ts ERROR_VARIABLE err_ts GET "${emitted_text}" provenance timestamp_utc)
if(err_ts OR "${prov_ts}" STREQUAL "")
    message(FATAL_ERROR "Missing provenance.timestamp_utc (err='${err_ts}')")
endif()
string(JSON prov_src ERROR_VARIABLE err_src GET "${emitted_text}" provenance source_template)
if(err_src OR "${prov_src}" STREQUAL "")
    message(FATAL_ERROR "Missing provenance.source_template (err='${err_src}')")
endif()
string(JSON resolved_factor ERROR_VARIABLE err_fac GET "${emitted_text}" commands 0 parameters upsampling_factor)
if(err_fac OR NOT "${resolved_factor}" STREQUAL "4")
    message(FATAL_ERROR "Expected CLI --set upsampling_factor=4 to override params-file 99, got '${resolved_factor}' (err='${err_fac}')")
endif()

# 2. Remove CSVs and re-run emitted JSON standalone (with zero CLI flags) from WORK_DIR
foreach(filename IN LISTS EXPECTED_FILES)
    file(REMOVE "${OUT_DIR}/${filename}")
endforeach()

execute_process(
    COMMAND "${RUNNER}" "${DEFAULT_EMIT}"
    WORKING_DIRECTORY "${WORK_DIR}"
    RESULT_VARIABLE rc2
    OUTPUT_VARIABLE out2
    ERROR_VARIABLE err2
)
if(NOT rc2 EQUAL 0)
    message(FATAL_ERROR "Run 2 (standalone re-run of emitted resolved_pipeline.json) failed (${rc2}):\nSTDOUT: ${out2}\nSTDERR: ${err2}")
endif()
assert_csv_outputs("${OUT_DIR}")

# 3. Positional template path + explicit --emit-resolved-json <custom_path>
execute_process(
    COMMAND "${RUNNER}"
        --params-file "${PARAMS_FILE}"
        --var whisker_id=0
        --var upsampling_factor=4
        --output-dir "${OUT_DIR}"
        --emit-resolved-json "${CUSTOM_EMIT}"
        "${TEMPLATE}"
    RESULT_VARIABLE rc3
    OUTPUT_VARIABLE out3
    ERROR_VARIABLE err3
)
if(NOT rc3 EQUAL 0)
    message(FATAL_ERROR "Run 3 (explicit --emit-resolved-json <path>) failed (${rc3}):\nSTDOUT: ${out3}\nSTDERR: ${err3}")
endif()
if(NOT EXISTS "${CUSTOM_EMIT}")
    message(FATAL_ERROR "Expected explicit emitted JSON at ${CUSTOM_EMIT}")
endif()

# 4. CLI argument syntax errors must exit with code 2
execute_process(
    COMMAND "${RUNNER}" --pipeline "${TEMPLATE}" "${TEMPLATE}"
    RESULT_VARIABLE rc_both
    OUTPUT_QUIET
    ERROR_VARIABLE err_both
)
if(NOT rc_both EQUAL 2)
    message(FATAL_ERROR "Expected exit code 2 when both --pipeline and positional path are given, got ${rc_both}")
endif()

execute_process(
    COMMAND "${RUNNER}" --pipeline "${TEMPLATE}" --var missing_equals
    RESULT_VARIABLE rc_noeq
    OUTPUT_QUIET
    ERROR_VARIABLE err_noeq
)
if(NOT rc_noeq EQUAL 2)
    message(FATAL_ERROR "Expected exit code 2 for --var without '=', got ${rc_noeq}")
endif()

execute_process(
    COMMAND "${RUNNER}" --pipeline "${TEMPLATE}" --var =value_only
    RESULT_VARIABLE rc_emptykey
    OUTPUT_QUIET
    ERROR_VARIABLE err_emptykey
)
if(NOT rc_emptykey EQUAL 2)
    message(FATAL_ERROR "Expected exit code 2 for --var with empty key, got ${rc_emptykey}")
endif()

execute_process(
    COMMAND "${RUNNER}" --pipeline "${TEMPLATE}" --output-dir
    RESULT_VARIABLE rc_noarg
    OUTPUT_QUIET
    ERROR_VARIABLE err_noarg
)
if(NOT rc_noarg EQUAL 2)
    message(FATAL_ERROR "Expected exit code 2 for --output-dir missing argument, got ${rc_noarg}")
endif()

# 5. Missing required variable fails in resolve phase with exit code 1
execute_process(
    COMMAND "${RUNNER}" --pipeline "${TEMPLATE}" --params-file "${PARAMS_FILE}"
    RESULT_VARIABLE rc_missing
    OUTPUT_QUIET
    ERROR_VARIABLE err_missing
)
if(NOT rc_missing EQUAL 1)
    message(FATAL_ERROR "Expected exit code 1 for missing required variable, got ${rc_missing}")
endif()
string(FIND "${err_missing}" "whisker_id" missing_pos)
if(missing_pos EQUAL -1)
    message(FATAL_ERROR "Expected stderr to name missing variable 'whisker_id', got: ${err_missing}")
endif()
