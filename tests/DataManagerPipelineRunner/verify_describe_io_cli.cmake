# CTest wrapper script verifying Step 3.1 --describe-io and --dry-run --json CLI:
#   - JSON schema & stdout purity (no stray log lines)
#   - Sub-pipeline discovery & deduplication (curvature_pipeline.json, sinc_upsample_pipeline.json)
#   - Resolved outputs under --output-dir without creating directories (zero I/O)
#   - --dry-run --json alias parity
#   - --allow-unbound-vars dynamic_io / dynamic_patterns reporting
#   - loops expansion in data[]
#   - exit 1 on validation failure while still emitting valid JSON
#
# Required variables:
#   RUNNER            - Path to DataManagerPipelineRunner executable
#   TEMPLATE          - Path to whisker_kinematics_cli_template.json
#   PARAMS_FILE       - Path to whisker_kinematics_cli_params.json
#   CONFIG_DIR        - Directory containing curvature_pipeline.json & sinc_upsample_pipeline.json
#   WORK_DIR          - Scratch directory cleaned before tests
#   EXPECTED_VERSION  - Expected PROJECT_VERSION

foreach(var IN ITEMS RUNNER TEMPLATE PARAMS_FILE CONFIG_DIR WORK_DIR EXPECTED_VERSION)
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

function(assert_json_array_contains_suffix json_text array_key expected_suffix)
    string(JSON arr_len ERROR_VARIABLE err LENGTH "${json_text}" "${array_key}")
    if(err)
        message(FATAL_ERROR "Failed to measure JSON array [${array_key}] (${err}). Raw stdout:\n${json_text}")
    endif()
    set(found FALSE)
    math(EXPR last_idx "${arr_len} - 1")
    if(arr_len GREATER 0)
        foreach(idx RANGE 0 ${last_idx})
            string(JSON elem GET "${json_text}" "${array_key}" ${idx})
            if(elem MATCHES "${expected_suffix}$")
                set(found TRUE)
                break()
            endif()
        endforeach()
    endif()
    if(NOT found)
        message(FATAL_ERROR "Expected JSON array [${array_key}] to contain suffix '${expected_suffix}'. Raw stdout:\n${json_text}")
    endif()
endfunction()

# 1. --describe-io on fully bound whisker_kinematics_cli_template.json
set(DRY_OUT_DIR "${WORK_DIR}/must_not_exist")
execute_process(
    COMMAND "${RUNNER}"
        --describe-io
        --pipeline "${TEMPLATE}"
        --params-file "${PARAMS_FILE}"
        --var whisker_id=0
        --var upsampling_factor=4
        --output-dir "${DRY_OUT_DIR}"
    RESULT_VARIABLE rc1
    OUTPUT_VARIABLE out1
    ERROR_VARIABLE err1
)
if(NOT rc1 EQUAL 0)
    message(FATAL_ERROR "Case 1 (--describe-io bound) failed (${rc1}):\nSTDOUT:\n${out1}\nSTDERR:\n${err1}")
endif()
if(EXISTS "${DRY_OUT_DIR}")
    message(FATAL_ERROR "Case 1 violated zero-I/O guarantee: --describe-io created ${DRY_OUT_DIR}")
endif()

assert_json_field("${out1}" "${EXPECTED_VERSION}" neuralyzer_version)
string(JSON git_sha ERROR_VARIABLE err_sha GET "${out1}" git_sha)
if(err_sha OR "${git_sha}" STREQUAL "")
    message(FATAL_ERROR "Case 1 missing non-empty git_sha (${err_sha}). Raw stdout:\n${out1}")
endif()
assert_json_field("${out1}" "1" schema_version)
assert_json_field("${out1}" "ON" valid)
assert_json_field("${out1}" "OFF" dynamic_io)
assert_json_array_length("${out1}" 0 missing_vars)
assert_json_array_length("${out1}" 0 errors)
assert_json_array_length("${out1}" 0 dynamic_patterns)

# Inputs: whisker_kinematics_time.csv, whisker_0.csv, curvature_pipeline.json, sinc_upsample_pipeline.json (deduped!)
assert_json_array_length("${out1}" 4 inputs)
assert_json_array_contains_suffix("${out1}" inputs "whisker_kinematics_time\\.csv")
assert_json_array_contains_suffix("${out1}" inputs "whisker_0\\.csv")
assert_json_array_contains_suffix("${out1}" inputs "curvature_pipeline\\.json")
assert_json_array_contains_suffix("${out1}" inputs "sinc_upsample_pipeline\\.json")

# Outputs: exact 5 CSV files under DRY_OUT_DIR
assert_json_array_length("${out1}" 5 outputs)
assert_json_array_contains_suffix("${out1}" outputs "must_not_exist/base_angle\\.csv")
assert_json_array_contains_suffix("${out1}" outputs "must_not_exist/follicle_xy\\.csv")
assert_json_array_contains_suffix("${out1}" outputs "must_not_exist/curvature\\.csv")
assert_json_array_contains_suffix("${out1}" outputs "must_not_exist/base_angle_4x\\.csv")
assert_json_array_contains_suffix("${out1}" outputs "must_not_exist/curvature_4x\\.csv")

# 2. --dry-run --json alias produces identical output
execute_process(
    COMMAND "${RUNNER}"
        --dry-run
        --json
        --pipeline "${TEMPLATE}"
        --params-file "${PARAMS_FILE}"
        --var whisker_id=0
        --var upsampling_factor=4
        --output-dir "${DRY_OUT_DIR}"
    RESULT_VARIABLE rc2
    OUTPUT_VARIABLE out2
    ERROR_VARIABLE err2
)
if(NOT rc2 EQUAL 0)
    message(FATAL_ERROR "Case 2 (--dry-run --json) failed (${rc2}):\nSTDOUT:\n${out2}\nSTDERR:\n${err2}")
endif()
if(NOT "${out2}" STREQUAL "${out1}")
    message(FATAL_ERROR "Case 2 expected --dry-run --json to match --describe-io identically.\nOUT1:\n${out1}\nOUT2:\n${out2}")
endif()

# 3. --describe-io --allow-unbound-vars reports concrete sub-pipelines + dynamic_io=true + dynamic_patterns
execute_process(
    COMMAND "${RUNNER}"
        --describe-io
        --allow-unbound-vars
        "${TEMPLATE}"
    RESULT_VARIABLE rc3
    OUTPUT_VARIABLE out3
    ERROR_VARIABLE err3
)
if(NOT rc3 EQUAL 0)
    message(FATAL_ERROR "Case 3 (--describe-io --allow-unbound-vars) failed (${rc3}):\nSTDOUT:\n${out3}\nSTDERR:\n${err3}")
endif()
assert_json_field("${out3}" "ON" valid)
assert_json_field("${out3}" "ON" dynamic_io)
assert_json_array_length("${out3}" 6 missing_vars)
assert_json_array_length("${out3}" 3 inputs)
assert_json_array_contains_suffix("${out3}" inputs "curvature_pipeline\\.json")
assert_json_array_contains_suffix("${out3}" inputs "sinc_upsample_pipeline\\.json")
assert_json_array_length("${out3}" 1 dynamic_patterns)
assert_json_array_contains_suffix("${out3}" dynamic_patterns "whisker_\\$\\{whisker_id\\}\\.csv")

# 4. loops expansion in data[] + dynamic ForEachKey honesty
set(LOOP_CFG "${WORK_DIR}/loop_and_dynamic.json")
file(WRITE "${LOOP_CFG}" "{
  \"schema_version\": 2,
  \"loops\": { \"wid\": { \"from\": 0, \"to\": 2 } },
  \"data\": [
    {
      \"data_type\": \"line\",
      \"name\": \"whisker_{wid}\",
      \"filepath\": \"lines/w_{wid}.csv\",
      \"format\": \"csv\"
    }
  ],
  \"commands\": [
    {
      \"command_name\": \"ForEachKey\",
      \"parameters\": {
        \"items\": [],
        \"variable\": \"k\",
        \"commands\": [
          {
            \"command_name\": \"SaveData\",
            \"parameters\": {
              \"data_key\": \"whisker_\${k}\",
              \"format\": \"csv\",
              \"path\": \"dyn_\${k}.csv\"
            }
          }
        ]
      }
    }
  ]
}")
execute_process(
    COMMAND "${RUNNER}" --describe-io "${LOOP_CFG}"
    RESULT_VARIABLE rc4
    OUTPUT_VARIABLE out4
    ERROR_VARIABLE err4
)
if(NOT rc4 EQUAL 0)
    message(FATAL_ERROR "Case 4 (loops + dynamic ForEachKey) failed (${rc4}):\nSTDOUT:\n${out4}\nSTDERR:\n${err4}")
endif()
assert_json_field("${out4}" "2" schema_version)
assert_json_field("${out4}" "ON" valid)
assert_json_field("${out4}" "ON" dynamic_io)
assert_json_array_length("${out4}" 3 inputs)
assert_json_array_contains_suffix("${out4}" inputs "lines/w_0\\.csv")
assert_json_array_contains_suffix("${out4}" inputs "lines/w_1\\.csv")
assert_json_array_contains_suffix("${out4}" inputs "lines/w_2\\.csv")
assert_json_array_length("${out4}" 1 dynamic_patterns)
assert_json_array_contains_suffix("${out4}" dynamic_patterns "dyn_\\$\\{k\\}\\.csv")

# 5. Invalid pipeline exits 1 while still emitting strictly valid JSON on stdout
set(BAD_CFG "${WORK_DIR}/bad_v2.json")
file(WRITE "${BAD_CFG}" "{
  \"schema_version\": 2,
  \"unknown_key\": 123,
  \"saves\": [
    { \"data_key\": \"missing\", \"format\": \"bogus_fmt\", \"path\": \"out.csv\" }
  ]
}")
execute_process(
    COMMAND "${RUNNER}" --describe-io "${BAD_CFG}"
    RESULT_VARIABLE rc5
    OUTPUT_VARIABLE out5
    ERROR_VARIABLE err5
)
if(NOT rc5 EQUAL 1)
    message(FATAL_ERROR "Case 5 (invalid pipeline) expected exit 1, got ${rc5}:\nSTDOUT:\n${out5}")
endif()
assert_json_field("${out5}" "OFF" valid)
assert_json_array_length("${out5}" 1 outputs)
assert_json_array_contains_suffix("${out5}" outputs "out\\.csv")
