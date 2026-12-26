# Fuzz testing with Google FuzzTest
# Only enabled when ENABLE_FUZZ_TESTING is ON and using Clang

if(NOT ENABLE_FUZZ_TESTING)
    return()
endif()

if (APPLE)
    message(STATUS "Testing Currenly not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing Currenly not supported on Windows")
    return()
endif()

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(WARNING "Fuzz testing requires Clang compiler. Skipping fuzz tests.")
    return()
endif()

# Fetch Google FuzzTest
Include(FetchContent)

# CRITICAL: Override abseil's find_package so FuzzTest uses vcpkg's abseil
# This prevents FuzzTest from fetching its own abseil via FetchContent
FetchContent_Declare(
    abseil-cpp
    FIND_PACKAGE_ARGS NAMES absl
#    OVERRIDE_FIND_PACKAGE
)

# get newer googletest to avoid conflicts
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.16.0
)

# Now find abseil from vcpkg - this will be used by FuzzTest
find_package(absl CONFIG REQUIRED)
message(STATUS "Found abseil from vcpkg - FuzzTest will use this version")


# Tell FuzzTest not to build its own RE2 and googletest since we have them or don't need them
set(FUZZTEST_BUILD_TESTING OFF CACHE BOOL "Disable FuzzTest's own tests" FORCE)

# Disable antlr4's bundled tests (pulled in transitively by fuzztest's grammar_codegen).
# These crash under AddressSanitizer during gtest_discover_tests.
set(ANTLR_BUILD_CPP_TESTS OFF CACHE BOOL "Disable ANTLR4 C++ tests" FORCE)

# Disable Riegeli dependency in Centipede (part of FuzzTest)
add_compile_definitions(CENTIPEDE_DISABLE_RIEGELI)

if(enableAddressSanitizer)
    # vcpkg's prebuilt libabsl_raw_hash_set.so / libabsl_btree are compiled without
    # ASan (ABSL_SWISSTABLE_ENABLE_GENERATIONS off, EmptyGeneration() == nullptr).
    # Defining NDEBUG_SANITIZER keeps Abseil SwissTable/BTree headers in fuzz targets
    # ABI-compatible with vcpkg's Abseil libraries.
    add_compile_definitions(NDEBUG_SANITIZER)
endif()

# Save and strip sanitizer flags across base and per-config variables so FuzzTest
# and GoogleTest compile without ASan (matching vcpkg's prebuilt non-ASan Abseil),
# while src/ libraries and our fuzz_*.cpp executables remain ASan-instrumented.
set(SAVED_CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
set(SAVED_CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
set(CMAKE_CXX_FLAGS "")
set(CMAKE_C_FLAGS "")

set(_fuzz_saved_flag_vars
    CMAKE_CXX_FLAGS_DEBUG
    CMAKE_CXX_FLAGS_RELEASE
    CMAKE_CXX_FLAGS_RELWITHDEBINFO
    CMAKE_C_FLAGS_DEBUG
    CMAKE_C_FLAGS_RELEASE
    CMAKE_C_FLAGS_RELWITHDEBINFO
    CMAKE_EXE_LINKER_FLAGS
    CMAKE_SHARED_LINKER_FLAGS
    CMAKE_MODULE_LINKER_FLAGS
    CMAKE_EXE_LINKER_FLAGS_DEBUG
    CMAKE_SHARED_LINKER_FLAGS_DEBUG
    CMAKE_MODULE_LINKER_FLAGS_DEBUG
)
foreach(_fvar IN LISTS _fuzz_saved_flag_vars)
    set(_SAVED_FUZZ_${_fvar} "${${_fvar}}")
    string(REGEX REPLACE "-fsanitize-coverage=[^ ]+" "" ${_fvar} "${${_fvar}}")
    string(REGEX REPLACE "-fsanitize=[^ ]+" "" ${_fvar} "${${_fvar}}")
endforeach()

FetchContent_Declare(
    fuzztest
    GIT_REPOSITORY https://github.com/google/fuzztest.git
    GIT_TAG 2025-02-14
)

# Build FuzzTest and its dependencies WITHOUT inherited flags to avoid conflicts
# We'll add necessary flags only to our fuzz test executables later
FetchContent_MakeAvailable(fuzztest)

# NOW link the instantiations after FuzzTest's abseil is available
if(TARGET absl_log_instantiations)
    # Link to FuzzTest's abseil log_internal_message
    if(TARGET absl::log_internal_message)
        target_link_libraries(absl::log_internal_message INTERFACE absl_log_instantiations)
    endif()
endif()


# Compile default ASan runtime options once as an OBJECT library so every fuzz
# executable directly links __asan_default_options() (overriding libclang_rt.asan's
# weak default for both CTest and direct `--fuzz=...` CLI invocations).
add_library(fuzz_asan_defaults OBJECT
    ${CMAKE_CURRENT_SOURCE_DIR}/fuzz_asan_defaults.cpp
)

# Helper function to link absl_log_instantiations and enable SanitizerCoverage
# on fuzz test executables so `--fuzz=... --fuzz_for=...` continuous fuzzing
# works out of the box without adding coverage overhead to src/ libraries.
# Configure with -DENABLE_FUZZ_COVERAGE=ON to also instrument src/ libraries.
function(add_fuzz_test_with_instantiations target_name)
    if(TARGET absl_log_instantiations)
        target_link_libraries(${target_name} PRIVATE absl_log_instantiations)
    endif()
    target_sources(${target_name} PRIVATE $<TARGET_OBJECTS:fuzz_asan_defaults>)
    if(NOT WHISKERTOOLBOX_FUZZ_COVERAGE_ACTIVE)
        target_compile_options(${target_name} PRIVATE
            -fsanitize-coverage=inline-8bit-counters
            -fsanitize-coverage=trace-cmp
        )
    endif()
endfunction()


#target_compile_definitions(fuzztest CENTIPEDE_DISABLE_RIEGELI)

# Restore flags for our fuzz test executables below
set(CMAKE_CXX_FLAGS "${SAVED_CMAKE_CXX_FLAGS}")
set(CMAKE_C_FLAGS "${SAVED_CMAKE_C_FLAGS}")
foreach(_fvar IN LISTS _fuzz_saved_flag_vars)
    set(${_fvar} "${_SAVED_FUZZ_${_fvar}}")
endforeach()

# Include fuzztest helpers
include(GoogleTest)

# ── Fuzz test registration ──
# We cannot use gtest_discover_tests() for fuzz test executables because they
# link an ASan-instrumented main against a non-ASan gtest library (fetched by
# FuzzTest). Running the executable to enumerate tests (which both POST_BUILD
# and PRE_TEST modes do) causes a SEGV in ParseGoogleTestFlagsOnly.
#
# Instead, register each fuzz executable as a single bundled ctest entry via
# add_test(). This skips test enumeration entirely.
#
# Usage:
#   add_fuzz_test(target_name)
#   add_fuzz_test(target_name PROPERTIES ENVIRONMENT "ASAN_OPTIONS=...;VAR=val")
# Meta-target aggregating all FuzzTest executables so CI and local fuzz runs
# can build only fuzz binaries without compiling the GUI app or unrelated tests.
add_custom_target(fuzz_all)

function(add_fuzz_test target_name)
    # Strip any trailing PROPERTIES / ENVIRONMENT that callers pass — we set our
    # own properties below and honour the caller's ENVIRONMENT value.
    # Iterate ARGV* directly (not ARGN) so semicolon-separated environment lists
    # such as "ASAN_OPTIONS=detect_leaks=0;QT_QPA_PLATFORM=offscreen" are not
    # split across list elements and truncated.
    set(_env "ASAN_OPTIONS=detect_leaks=0")

    math(EXPR _last_arg "${ARGC} - 1")
    if(_last_arg GREATER_EQUAL 3)
        foreach(_i RANGE 1 ${_last_arg})
            if("${ARGV${_i}}" STREQUAL "PROPERTIES")
                math(EXPR _k "${_i} + 1")
                while(_k LESS _last_arg)
                    math(EXPR _v "${_k} + 1")
                    if("${ARGV${_k}}" STREQUAL "ENVIRONMENT")
                        set(_env "${ARGV${_v}}")
                    endif()
                    math(EXPR _k "${_k} + 2")
                endwhile()
                break()
            endif()
        endforeach()
    endif()

    add_test(
        NAME ${target_name}_all
        COMMAND ${target_name}
        WORKING_DIRECTORY $<TARGET_FILE_DIR:${target_name}>
    )
    set_tests_properties(${target_name}_all PROPERTIES
        ENVIRONMENT "${_env}"
        LABELS "fuzz"
    )
    add_dependencies(fuzz_all ${target_name})
endfunction()

# Add subdirectories for different types of fuzz tests
add_subdirectory(unit)
add_subdirectory(integration)

# Create corpus directory structure if it doesn't exist
file(MAKE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/corpus)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/corpus/unit)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/corpus/integration)
