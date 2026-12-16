# Verifies DataManagerPipelineRunner end-to-end Parquet save, reload, --validate, and --describe-io.
#
# Expected -D arguments:
#   RUNNER     - path to DataManagerPipelineRunner executable
#   CONFIG_DIR - directory containing whisker_kinematics_time.csv and whisker_0.csv
#   WORK_DIR   - temporary directory created/cleaned for test outputs

if(NOT DEFINED RUNNER OR NOT DEFINED CONFIG_DIR OR NOT DEFINED WORK_DIR)
    message(FATAL_ERROR "RUNNER, CONFIG_DIR, and WORK_DIR must be defined")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/out")

set(SAVE_CFG "${WORK_DIR}/save_parquet.json")
file(WRITE "${SAVE_CFG}" "{
  \"schema_version\": 2,
  \"variables\": {
    \"config_dir\": \"${CONFIG_DIR}\",
    \"output_dir\": \"${WORK_DIR}/out\"
  },
  \"data\": [
    {
      \"data_type\": \"time\",
      \"name\": \"camera\",
      \"filepath\": \"\${config_dir}/whisker_kinematics_time.csv\",
      \"format\": \"csv_binary_state\",
      \"column\": 1,
      \"header_lines_to_skip\": 1
    },
    {
      \"data_type\": \"line\",
      \"name\": \"whisker_0\",
      \"filepath\": \"\${config_dir}/whisker_0.csv\",
      \"format\": \"csv\",
      \"delimiter\": \",\",
      \"clock\": \"camera\"
    }
  ],
  \"transformations\": {
    \"metadata\": { \"name\": \"parquet_cli_test\" },
    \"steps\": [
      {
        \"step_id\": \"s1\",
        \"transform_name\": \"Calculate Line Angle\",
        \"input_key\": \"whisker_0\",
        \"output_key\": \"base_angle\",
        \"phase\": 0,
        \"parameters\": { \"position\": 0.2, \"method\": \"Direct Points\" }
      },
      {
        \"step_id\": \"s2\",
        \"transform_name\": \"Extract Point from Line\",
        \"input_key\": \"whisker_0\",
        \"output_key\": \"follicle_xy\",
        \"phase\": 0,
        \"parameters\": { \"position\": 0.0, \"method\": \"Direct\" }
      }
    ]
  },
  \"saves\": [
    {
      \"data_key\": \"base_angle\",
      \"format\": \"parquet\",
      \"path\": \"\${output_dir}/base_angle.parquet\",
      \"format_options\": { \"compression\": \"Snappy\", \"use_float64\": false }
    },
    {
      \"data_key\": \"follicle_xy\",
      \"format\": \"parquet\",
      \"path\": \"\${output_dir}/follicle_xy.parquet\",
      \"format_options\": { \"compression\": \"Zstd\", \"include_entity_id\": true }
    }
  ]
}
")

# 1. --validate --json passes with zero errors
execute_process(
    COMMAND "${RUNNER}" --validate --json "${SAVE_CFG}"
    RESULT_VARIABLE VAL_RC
    OUTPUT_VARIABLE VAL_OUT
    ERROR_VARIABLE VAL_ERR
)
if(NOT VAL_RC EQUAL 0)
    message(FATAL_ERROR "Parquet --validate failed (${VAL_RC}):\nSTDOUT: ${VAL_OUT}\nSTDERR: ${VAL_ERR}")
endif()
string(JSON VAL_VALID GET "${VAL_OUT}" valid)
if(NOT VAL_VALID STREQUAL "ON" AND NOT VAL_VALID STREQUAL "true")
    message(FATAL_ERROR "Expected valid=true from --validate, got:\n${VAL_OUT}")
endif()

# 2. --describe-io reports both Parquet outputs
execute_process(
    COMMAND "${RUNNER}" --describe-io "${SAVE_CFG}"
    RESULT_VARIABLE DIO_RC
    OUTPUT_VARIABLE DIO_OUT
    ERROR_VARIABLE DIO_ERR
)
if(NOT DIO_RC EQUAL 0)
    message(FATAL_ERROR "Parquet --describe-io failed (${DIO_RC}):\nSTDOUT: ${DIO_OUT}\nSTDERR: ${DIO_ERR}")
endif()
string(JSON OUT_LEN LENGTH "${DIO_OUT}" outputs)
if(NOT OUT_LEN EQUAL 2)
    message(FATAL_ERROR "Expected 2 Parquet outputs in --describe-io, got ${OUT_LEN}:\n${DIO_OUT}")
endif()

# 3. Execute pipeline and verify PAR1 magic header on both written Parquet files
execute_process(
    COMMAND "${RUNNER}" "${SAVE_CFG}"
    RESULT_VARIABLE RUN_RC
    OUTPUT_VARIABLE RUN_OUT
    ERROR_VARIABLE RUN_ERR
)
if(NOT RUN_RC EQUAL 0)
    message(FATAL_ERROR "Parquet pipeline run failed (${RUN_RC}):\nSTDOUT: ${RUN_OUT}\nSTDERR: ${RUN_ERR}")
endif()

foreach(fname IN ITEMS base_angle.parquet follicle_xy.parquet)
    set(fpath "${WORK_DIR}/out/${fname}")
    if(NOT EXISTS "${fpath}")
        message(FATAL_ERROR "Missing expected Parquet output: ${fpath}")
    endif()
    file(READ "${fpath}" magic LIMIT 4 HEX)
    # ASCII "PAR1" == 0x50 0x41 0x52 0x31
    if(NOT magic STREQUAL "50415231")
        message(FATAL_ERROR "File ${fpath} does not start with Parquet magic PAR1 (got hex: ${magic})")
    endif()
endforeach()

# 4. Reload both Parquet files in a second pipeline and re-save to CSV
set(RELOAD_CFG "${WORK_DIR}/reload_parquet.json")
file(WRITE "${RELOAD_CFG}" "{
  \"schema_version\": 2,
  \"data\": [
    {
      \"data_type\": \"analog\",
      \"name\": \"reloaded_angle\",
      \"filepath\": \"${WORK_DIR}/out/base_angle.parquet\",
      \"format\": \"parquet\"
    },
    {
      \"data_type\": \"points\",
      \"name\": \"reloaded_follicle\",
      \"filepath\": \"${WORK_DIR}/out/follicle_xy.parquet\",
      \"format\": \"parquet\",
      \"entity_id_column\": \"EntityID\"
    }
  ],
  \"saves\": [
    {
      \"data_key\": \"reloaded_angle\",
      \"format\": \"csv\",
      \"path\": \"${WORK_DIR}/out/reloaded_angle.csv\",
      \"format_options\": { \"has_header\": true }
    },
    {
      \"data_key\": \"reloaded_follicle\",
      \"format\": \"csv\",
      \"path\": \"${WORK_DIR}/out/reloaded_follicle.csv\",
      \"format_options\": { \"has_header\": true }
    }
  ]
}
")

execute_process(
    COMMAND "${RUNNER}" "${RELOAD_CFG}"
    RESULT_VARIABLE RELOAD_RC
    OUTPUT_VARIABLE RELOAD_OUT
    ERROR_VARIABLE RELOAD_ERR
)
if(NOT RELOAD_RC EQUAL 0)
    message(FATAL_ERROR "Parquet reload pipeline failed (${RELOAD_RC}):\nSTDOUT: ${RELOAD_OUT}\nSTDERR: ${RELOAD_ERR}")
endif()

foreach(fname IN ITEMS reloaded_angle.csv reloaded_follicle.csv)
    set(fpath "${WORK_DIR}/out/${fname}")
    if(NOT EXISTS "${fpath}")
        message(FATAL_ERROR "Missing reloaded CSV output: ${fpath}")
    endif()
    file(STRINGS "${fpath}" lines)
    list(LENGTH lines line_count)
    if(line_count LESS 2)
        message(FATAL_ERROR "Reloaded CSV ${fpath} has fewer than 2 lines (${line_count})")
    endif()
endforeach()
