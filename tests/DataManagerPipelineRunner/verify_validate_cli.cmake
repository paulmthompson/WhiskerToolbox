# CTest wrapper script verifying Step 2.3 --validate CLI and schema_version 2 strictness:
#   --validate, --validate --json, --validate --allow-unbound-vars --json,
#   strict stdout JSON purity, zero-I/O guarantee, schema_version 2 strict keys,
#   and negative cases (broken transform, bad save format, bad V2 sub-pipeline, missing var).
#
# Required variables:
#   RUNNER       - Path to DataManagerPipelineRunner executable
#   TEMPLATE     - Path to whisker_kinematics_cli_template.json
#   PARAMS_FILE  - Path to whisker_kinematics_cli_params.json
#   CONFIG_DIR   - Directory containing curvature_pipeline.json & sinc_upsample_pipeline.json
#   WORK_DIR     - Scratch directory cleaned before tests

foreach(var IN ITEMS RUNNER TEMPLATE PARAMS_FILE CONFIG_DIR WORK_DIR)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "Missing required variable: ${var}")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

function(assert_json_field json_text expected_val)
    set(keys ${ARGN})
    string(JSON actual ERROR_VARIABLE err GET "${json_text}" ${keys})
    if(err)
        message(FATAL_ERROR "Failed to parse JSON or read field [${keys}] (${err}). Raw stdout:\n${json_text}")
    endif()
    if(NOT "${actual}" STREQUAL "${expected_val}")
        message(FATAL_ERROR "Expected JSON [${keys}] == '${expected_val}', got '${actual}'. Raw stdout:\n${json_text}")
    endif()
endfunction()

function(assert_json_array_length json_text expected_len)
    set(keys ${ARGN})
    string(JSON actual_len ERROR_VARIABLE err LENGTH "${json_text}" ${keys})
    if(err)
        message(FATAL_ERROR "Failed to measure JSON array [${keys}] (${err}). Raw stdout:\n${json_text}")
    endif()
    if(NOT actual_len EQUAL expected_len)
        message(FATAL_ERROR "Expected JSON array [${keys}] length == ${expected_len}, got ${actual_len}. Raw stdout:\n${json_text}")
    endif()
endfunction()

# 1. --validate --allow-unbound-vars --json on parameterized template -> exit 0, valid=true, 6 missing_vars
execute_process(
    COMMAND "${RUNNER}"
        --validate
        --allow-unbound-vars
        --json
        --pipeline "${TEMPLATE}"
    RESULT_VARIABLE rc1
    OUTPUT_VARIABLE out1
    ERROR_VARIABLE err1
)
if(NOT rc1 EQUAL 0)
    message(FATAL_ERROR "Case 1 (--validate --allow-unbound-vars --json) failed (${rc1}):\nSTDOUT:\n${out1}\nSTDERR:\n${err1}")
endif()
assert_json_field("${out1}" "ON" valid)
assert_json_field("${out1}" "1" schema_version)
assert_json_array_length("${out1}" 0 errors)
assert_json_array_length("${out1}" 6 missing_vars)

# 2. --validate --json WITHOUT --allow-unbound-vars -> exit 1, valid=false, 6 missing_vars
execute_process(
    COMMAND "${RUNNER}"
        --validate
        --json
        "${TEMPLATE}"
    RESULT_VARIABLE rc2
    OUTPUT_VARIABLE out2
    ERROR_VARIABLE err2
)
if(NOT rc2 EQUAL 1)
    message(FATAL_ERROR "Case 2 (--validate --json with missing vars) expected exit 1, got ${rc2}:\nSTDOUT:\n${out2}\nSTDERR:\n${err2}")
endif()
assert_json_field("${out2}" "OFF" valid)
assert_json_array_length("${out2}" 6 missing_vars)

# 3. --validate --json with full variable bindings + --output-dir -> exit 0, valid=true, missing_vars=[], zero I/O
set(DRY_OUT_DIR "${WORK_DIR}/must_not_be_created")
execute_process(
    COMMAND "${RUNNER}"
        --validate
        --json
        --pipeline "${TEMPLATE}"
        --params-file "${PARAMS_FILE}"
        --var whisker_id=0
        --var upsampling_factor=4
        --output-dir "${DRY_OUT_DIR}"
    RESULT_VARIABLE rc3
    OUTPUT_VARIABLE out3
    ERROR_VARIABLE err3
)
if(NOT rc3 EQUAL 0)
    message(FATAL_ERROR "Case 3 (--validate --json fully bound) failed (${rc3}):\nSTDOUT:\n${out3}\nSTDERR:\n${err3}")
endif()
assert_json_field("${out3}" "ON" valid)
assert_json_array_length("${out3}" 0 errors)
assert_json_array_length("${out3}" 0 missing_vars)
if(EXISTS "${DRY_OUT_DIR}")
    message(FATAL_ERROR "Case 3 violated zero-I/O guarantee: --validate created ${DRY_OUT_DIR}")
endif()

# Copy sub-pipelines into WORK_DIR for schema_version 2 mutation tests
file(COPY
    "${CONFIG_DIR}/curvature_pipeline.json"
    "${CONFIG_DIR}/sinc_upsample_pipeline.json"
    DESTINATION "${WORK_DIR}"
)

file(READ "${TEMPLATE}" template_text)
string(JSON v2_valid_text ERROR_VARIABLE err_set SET "${template_text}" schema_version "2")
if(err_set)
    message(FATAL_ERROR "Failed to construct v2 template JSON: ${err_set}")
endif()

# 4. Valid schema_version 2 template
set(V2_VALID_FILE "${WORK_DIR}/v2_valid.json")
file(WRITE "${V2_VALID_FILE}" "${v2_valid_text}")
execute_process(
    COMMAND "${RUNNER}"
        --validate
        --allow-unbound-vars
        --json
        "${V2_VALID_FILE}"
    RESULT_VARIABLE rc4
    OUTPUT_VARIABLE out4
    ERROR_VARIABLE err4
)
if(NOT rc4 EQUAL 0)
    message(FATAL_ERROR "Case 4 (valid schema_version 2) failed (${rc4}):\nSTDOUT:\n${out4}\nSTDERR:\n${err4}")
endif()
assert_json_field("${out4}" "ON" valid)
assert_json_field("${out4}" "2" schema_version)
assert_json_array_length("${out4}" 0 errors)

# 5. schema_version 2 with unknown top-level key -> exit 1
string(JSON v2_bad_root SET "${v2_valid_text}" bogus_top_key "\"oops\"")
set(V2_BAD_ROOT_FILE "${WORK_DIR}/v2_bad_root.json")
file(WRITE "${V2_BAD_ROOT_FILE}" "${v2_bad_root}")
execute_process(
    COMMAND "${RUNNER}" --validate --allow-unbound-vars --json "${V2_BAD_ROOT_FILE}"
    RESULT_VARIABLE rc5
    OUTPUT_VARIABLE out5
    ERROR_VARIABLE err5
)
if(NOT rc5 EQUAL 1)
    message(FATAL_ERROR "Case 5 (unknown top-level key in v2) expected exit 1, got ${rc5}:\n${out5}")
endif()
assert_json_field("${out5}" "OFF" valid)
assert_json_field("${out5}" "2" schema_version)
string(FIND "${out5}" "bogus_top_key" pos5)
if(pos5 EQUAL -1)
    message(FATAL_ERROR "Case 5 expected error mentioning 'bogus_top_key', got:\n${out5}")
endif()

# 6. schema_version 2 with stray saves[0].upsample -> exit 1
string(JSON v2_bad_save SET "${v2_valid_text}" saves 0 upsample "true")
set(V2_BAD_SAVE_FILE "${WORK_DIR}/v2_bad_save.json")
file(WRITE "${V2_BAD_SAVE_FILE}" "${v2_bad_save}")
execute_process(
    COMMAND "${RUNNER}" --validate --allow-unbound-vars --json "${V2_BAD_SAVE_FILE}"
    RESULT_VARIABLE rc6
    OUTPUT_VARIABLE out6
    ERROR_VARIABLE err6
)
if(NOT rc6 EQUAL 1)
    message(FATAL_ERROR "Case 6 (stray saves[].upsample in v2) expected exit 1, got ${rc6}:\n${out6}")
endif()
assert_json_field("${out6}" "OFF" valid)
string(FIND "${out6}" "upsample" pos6)
if(pos6 EQUAL -1)
    message(FATAL_ERROR "Case 6 expected error mentioning 'upsample', got:\n${out6}")
endif()

# 7. Typo in V1 transform_name -> exit 1
string(JSON v2_bad_tx SET "${v2_valid_text}" transformations steps 0 transform_name "\"Calculate Line Angel\"")
set(V2_BAD_TX_FILE "${WORK_DIR}/v2_bad_tx.json")
file(WRITE "${V2_BAD_TX_FILE}" "${v2_bad_tx}")
execute_process(
    COMMAND "${RUNNER}" --validate --allow-unbound-vars --json "${V2_BAD_TX_FILE}"
    RESULT_VARIABLE rc7
    OUTPUT_VARIABLE out7
    ERROR_VARIABLE err7
)
if(NOT rc7 EQUAL 1)
    message(FATAL_ERROR "Case 7 (bad V1 transform_name) expected exit 1, got ${rc7}:\n${out7}")
endif()
assert_json_field("${out7}" "OFF" valid)
string(FIND "${out7}" "Calculate Line Angel" pos7)
if(pos7 EQUAL -1)
    message(FATAL_ERROR "Case 7 expected error mentioning 'Calculate Line Angel', got:\n${out7}")
endif()

# 8. Bad save format -> exit 1
string(JSON v2_bad_fmt SET "${v2_valid_text}" saves 0 format "\"nonexistent_saver\"")
set(V2_BAD_FMT_FILE "${WORK_DIR}/v2_bad_fmt.json")
file(WRITE "${V2_BAD_FMT_FILE}" "${v2_bad_fmt}")
execute_process(
    COMMAND "${RUNNER}" --validate --allow-unbound-vars --json "${V2_BAD_FMT_FILE}"
    RESULT_VARIABLE rc8
    OUTPUT_VARIABLE out8
    ERROR_VARIABLE err8
)
if(NOT rc8 EQUAL 1)
    message(FATAL_ERROR "Case 8 (bad save format) expected exit 1, got ${rc8}:\n${out8}")
endif()
assert_json_field("${out8}" "OFF" valid)
string(FIND "${out8}" "nonexistent_saver" pos8)
if(pos8 EQUAL -1)
    message(FATAL_ERROR "Case 8 expected error mentioning 'nonexistent_saver', got:\n${out8}")
endif()

# 9. Bad V2 sub-pipeline JSON (unknown transform inside sub-pipeline) -> exit 1
set(BAD_SUBPIPE "${WORK_DIR}/bad_subpipeline.json")
file(WRITE "${BAD_SUBPIPE}" "{\"steps\":[{\"step_id\":\"s1\",\"transform_name\":\"NoSuchV2Transform\"}]}")
string(JSON v2_bad_sub SET "${v2_valid_text}" commands 1 parameters pipeline_path "\"bad_subpipeline.json\"")
set(V2_BAD_SUB_FILE "${WORK_DIR}/v2_bad_sub.json")
file(WRITE "${V2_BAD_SUB_FILE}" "${v2_bad_sub}")
execute_process(
    COMMAND "${RUNNER}" --validate --allow-unbound-vars --json "${V2_BAD_SUB_FILE}"
    RESULT_VARIABLE rc9
    OUTPUT_VARIABLE out9
    ERROR_VARIABLE err9
)
if(NOT rc9 EQUAL 1)
    message(FATAL_ERROR "Case 9 (bad V2 sub-pipeline) expected exit 1, got ${rc9}:\n${out9}")
endif()
assert_json_field("${out9}" "OFF" valid)
string(FIND "${out9}" "NoSuchV2Transform" pos9)
if(pos9 EQUAL -1)
    message(FATAL_ERROR "Case 9 expected error mentioning 'NoSuchV2Transform', got:\n${out9}")
endif()

# 10. Incompatible V2 TypeChainResolver input type (Analog fed to curvature_pipeline.json) -> exit 1
set(V2_BAD_TYPE_FILE "${WORK_DIR}/v2_bad_typechain.json")
file(WRITE "${V2_BAD_TYPE_FILE}" "{
  \"schema_version\": 2,
  \"data\": [
    {\"filepath\": \"fake.csv\", \"data_type\": \"analog\", \"format\": \"csv\", \"name\": \"sig\"}
  ],
  \"commands\": [
    {
      \"command_name\": \"RunTransformsV2Pipeline\",
      \"parameters\": {
        \"input_key\": \"sig\",
        \"output_key\": \"curv\",
        \"pipeline_path\": \"curvature_pipeline.json\"
      }
    }
  ]
}")
execute_process(
    COMMAND "${RUNNER}" --validate --json "${V2_BAD_TYPE_FILE}"
    RESULT_VARIABLE rc10
    OUTPUT_VARIABLE out10
    ERROR_VARIABLE err10
)
if(NOT rc10 EQUAL 1)
    message(FATAL_ERROR "Case 10 (incompatible TypeChainResolver input) expected exit 1, got ${rc10}:\n${out10}")
endif()
assert_json_field("${out10}" "OFF" valid)
string(FIND "${out10}" "CalculateLineCurvature" pos10)
if(pos10 EQUAL -1)
    message(FATAL_ERROR "Case 10 expected error mentioning 'CalculateLineCurvature', got:\n${out10}")
endif()
