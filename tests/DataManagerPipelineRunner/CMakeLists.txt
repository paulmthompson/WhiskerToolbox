if (APPLE)
    message(STATUS "Testing Currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing Currently not supported on Windows")
    return()
endif()

if (NOT TARGET DataManagerPipelineRunner)
    message(FATAL_ERROR "DataManagerPipelineRunner target must be built before its tests")
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

function(configure_pipeline_runner_test test_name)
    if (WIN32)
        # Prepend in reverse priority order so CMAKE_BINARY_DIR ends up first on PATH.
        set(_path_mods)
        if (DEFINED CUDAToolkit_BIN_DIR AND EXISTS "${CUDAToolkit_BIN_DIR}")
            list(APPEND _path_mods "PATH=path_list_prepend:${CUDAToolkit_BIN_DIR}")
        endif()
        if (DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
            set(_vcpkg_bin "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
            if (EXISTS "${_vcpkg_bin}")
                list(APPEND _path_mods "PATH=path_list_prepend:${_vcpkg_bin}")
            endif()
        endif()
        if (EXISTS "${CMAKE_BINARY_DIR}/_deps/torch-src/lib")
            list(APPEND _path_mods
                    "PATH=path_list_prepend:${CMAKE_BINARY_DIR}/_deps/torch-src/lib")
        endif()
        list(APPEND _path_mods
                "PATH=path_list_prepend:${CMAKE_BINARY_DIR}/bin"
                "PATH=path_list_prepend:${CMAKE_BINARY_DIR}")
        set_tests_properties(${test_name} PROPERTIES ENVIRONMENT_MODIFICATION "${_path_mods}")
    else()
        set_tests_properties(
                ${test_name}
                PROPERTIES ENVIRONMENT "ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0")
    endif()
endfunction()

set(DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/configs")
set(DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR
        "${CMAKE_CURRENT_BINARY_DIR}/configs")
set(TEST_MULTIPHASE_OUTPUT_DIR
        "${CMAKE_CURRENT_BINARY_DIR}/multiphase_outputs")

file(MAKE_DIRECTORY "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}")
set(TEST_CONFIG_DIR "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}")

configure_file(
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/run_transformsv2_sinc_pipeline.json.in"
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/run_transformsv2_sinc_pipeline.json"
        @ONLY)
configure_file(
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/whisker_kinematics_multiphase.json.in"
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/whisker_kinematics_multiphase.json"
        @ONLY)

file(COPY
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/sinc_upsample_pipeline.json"
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/curvature_pipeline.json"
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/whisker_kinematics_time.csv"
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/whisker_0.csv"
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/whisker_kinematics_cli_template.json"
        "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/whisker_kinematics_cli_params.json"
        DESTINATION "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}")

add_test(
        NAME DataManagerPipelineRunner_success_empty_pipeline
        COMMAND $<TARGET_FILE:DataManagerPipelineRunner>
                "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/empty_pipeline.json")
configure_pipeline_runner_test(DataManagerPipelineRunner_success_empty_pipeline)

add_test(
        NAME DataManagerPipelineRunner_failure_missing_save_key
        COMMAND $<TARGET_FILE:DataManagerPipelineRunner>
                "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_DIR}/missing_save_key.json")
configure_pipeline_runner_test(DataManagerPipelineRunner_failure_missing_save_key)
set_tests_properties(
        DataManagerPipelineRunner_failure_missing_save_key
        PROPERTIES WILL_FAIL TRUE)

add_test(
        NAME DataManagerPipelineRunner_run_transformsv2_sinc_pipeline
        COMMAND $<TARGET_FILE:DataManagerPipelineRunner>
                --no-saves
                --no-load-transform
                "${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/run_transformsv2_sinc_pipeline.json")
configure_pipeline_runner_test(DataManagerPipelineRunner_run_transformsv2_sinc_pipeline)

add_test(
        NAME DataManagerPipelineRunner_whisker_kinematics_multiphase
        COMMAND ${CMAKE_COMMAND}
                "-DRUNNER=$<TARGET_FILE:DataManagerPipelineRunner>"
                "-DCONFIG=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/whisker_kinematics_multiphase.json"
                "-DOUTPUT_DIR=${TEST_MULTIPHASE_OUTPUT_DIR}"
                "-DEXPECTED_OUTPUTS=base_angle.csv,follicle_xy.csv,curvature.csv,base_angle_4x.csv,curvature_4x.csv"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/verify_pipeline_outputs.cmake")
configure_pipeline_runner_test(DataManagerPipelineRunner_whisker_kinematics_multiphase)

add_test(
        NAME DataManagerPipelineRunner_version_json
        COMMAND ${CMAKE_COMMAND}
                "-DRUNNER=$<TARGET_FILE:DataManagerPipelineRunner>"
                "-DEXPECTED_VERSION=${PROJECT_VERSION}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/verify_version_output.cmake")
configure_pipeline_runner_test(DataManagerPipelineRunner_version_json)

add_test(
        NAME DataManagerPipelineRunner_cli_flags
        COMMAND ${CMAKE_COMMAND}
                "-DRUNNER=$<TARGET_FILE:DataManagerPipelineRunner>"
                "-DTEMPLATE=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/whisker_kinematics_cli_template.json"
                "-DPARAMS_FILE=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/whisker_kinematics_cli_params.json"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli_flags_test"
                "-DEXPECTED_VERSION=${PROJECT_VERSION}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/verify_cli_flags.cmake")
configure_pipeline_runner_test(DataManagerPipelineRunner_cli_flags)

add_test(
        NAME DataManagerPipelineRunner_validate
        COMMAND ${CMAKE_COMMAND}
                "-DRUNNER=$<TARGET_FILE:DataManagerPipelineRunner>"
                "-DTEMPLATE=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/whisker_kinematics_cli_template.json"
                "-DPARAMS_FILE=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/whisker_kinematics_cli_params.json"
                "-DCONFIG_DIR=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/validate_cli_test"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/verify_validate_cli.cmake")
configure_pipeline_runner_test(DataManagerPipelineRunner_validate)

add_test(
        NAME DataManagerPipelineRunner_describe_io
        COMMAND ${CMAKE_COMMAND}
                "-DRUNNER=$<TARGET_FILE:DataManagerPipelineRunner>"
                "-DTEMPLATE=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/whisker_kinematics_cli_template.json"
                "-DPARAMS_FILE=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}/whisker_kinematics_cli_params.json"
                "-DCONFIG_DIR=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/describe_io_cli_test"
                "-DEXPECTED_VERSION=${PROJECT_VERSION}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/verify_describe_io_cli.cmake")
configure_pipeline_runner_test(DataManagerPipelineRunner_describe_io)

if (ENABLE_PARQUET)
    add_test(
            NAME DataManagerPipelineRunner_parquet_io
            COMMAND ${CMAKE_COMMAND}
                    "-DRUNNER=$<TARGET_FILE:DataManagerPipelineRunner>"
                    "-DCONFIG_DIR=${DATAMANAGER_PIPELINE_RUNNER_TEST_CONFIG_BINARY_DIR}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/parquet_cli_test"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/verify_parquet_cli.cmake")
    configure_pipeline_runner_test(DataManagerPipelineRunner_parquet_io)
endif()
