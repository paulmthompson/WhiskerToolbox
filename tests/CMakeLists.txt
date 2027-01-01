Include(FetchContent)

FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        v3.7.1 # or a later release
)

FetchContent_MakeAvailable(Catch2)

list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)

include(Catch)

# Apply CTest properties containing semicolons (e.g. multi-entry ENVIRONMENT or
# LABELS lists) to tests registered by catch_discover_tests(). Catch2's
# catch_discover_tests() expands semicolons in its PROPERTIES list, splitting
# multi-entry values into malformed key/value pairs. Appending a generated CTest
# include file via TEST_INCLUDE_FILES preserves every argument verbatim via
# ARGV* and applies it directly to ${<target>_TESTS}.
function(set_catch_discovered_tests_properties target)
    math(EXPR _last_arg "${ARGC} - 1")
    set(_props_code "")
    if(_last_arg GREATER_EQUAL 1)
        foreach(_i RANGE 1 ${_last_arg})
            set(_arg "${ARGV${_i}}")
            if(_arg MATCHES "[^-./:a-zA-Z0-9_]")
                string(APPEND _props_code " [==[${_arg}]==]")
            else()
                string(APPEND _props_code " ${_arg}")
            endif()
        endforeach()
    endif()

    set(_props_file "${CMAKE_CURRENT_BINARY_DIR}/${target}_properties.cmake")
    file(WRITE "${_props_file}"
        "if(DEFINED ${target}_TESTS AND NOT \"\${${target}_TESTS}\" STREQUAL \"\")\n"
        "  set_tests_properties(\${${target}_TESTS}${_props_code})\n"
        "endif()\n"
    )
    set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${_props_file}")
endfunction()

# Shared test-only helper libraries (built with the preset's own optimization/sanitizer flags
# so both Catch2 suites and FuzzTest harnesses link against a single compiled archive).
add_subdirectory(shared)

# Keep fuzz harnesses on the preset's own optimization/sanitizer flags.
if (ENABLE_FUZZ_TESTING)
    add_subdirectory(fuzz)
endif()

# Optional C++ compile flags applied exclusively to targets under tests/
# (src/ and benchmark/ always inherit the preset's normal flags unchanged).
# Examples: "-O1" (fast Catch2 builds), "-O1 -UNDEBUG", "-O0", or "" (inherit preset).
set(WHISKERTOOLBOX_TEST_CXX_FLAGS "" CACHE STRING
    "Extra C++ compile options applied exclusively to targets under tests/")

if (WHISKERTOOLBOX_TEST_CXX_FLAGS)
    separate_arguments(_wt_test_cxx_flags NATIVE_COMMAND "${WHISKERTOOLBOX_TEST_CXX_FLAGS}")
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:${_wt_test_cxx_flags}>)
    message(STATUS "Test-only C++ flags (tests/): ${WHISKERTOOLBOX_TEST_CXX_FLAGS}")
endif()

add_subdirectory(Observer)
add_subdirectory(TimeFrame)
add_subdirectory(TimeController)
add_subdirectory(Entity)
add_subdirectory(CoreGeometry)
add_subdirectory(CoreMath)
add_subdirectory(CoreUtilities)
add_subdirectory(ParameterSchema)
add_subdirectory(Diagnostics)
add_subdirectory(CorePlotting)
add_subdirectory(SpatialIndex)

#Some stack smashing errors occur when linking the StateEstimation tests with ASAN AND COVERAGE on with gcc-debug.
if (NOT enableAddressSanitizer AND NOT CODE_COVERAGE)
    add_subdirectory(StateEstimation)
endif()

add_subdirectory(DataManager)
add_subdirectory(DataManagerPipelineRunner)
add_subdirectory(TriageSession)
add_subdirectory(GatherResult)
add_subdirectory(PlotDataExport)

add_subdirectory(TransformsV2)
add_subdirectory(TensorDesign)
add_subdirectory(DataSynthesizer)

add_subdirectory(MLCore)

add_subdirectory(PlottingSVG)

add_subdirectory(DeepLearning)
add_subdirectory(python_bindings)
add_subdirectory(Commands)
if (ENABLE_UI)
        add_subdirectory(PlottingOpenGL)
        add_subdirectory(WhiskerToolbox)
endif()

