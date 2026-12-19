include(FetchContent)

# Disable Google Benchmark's own test suite and -Werror (GCC 15 libstdc++ <regex>
# triggers false-positive -Wmaybe-uninitialized inside benchmark_register.cc)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "Disable benchmark tests" FORCE)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "Disable benchmark gtest tests" FORCE)
set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "Disable -Werror in Google Benchmark" FORCE)

FetchContent_Declare(
    benchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG        v1.9.4
)

FetchContent_MakeAvailable(benchmark)

find_package(Python3 COMPONENTS Interpreter)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/benchmark)

# ============================================================================
# Layer 1: Deterministic Allocation & Transfer Contracts (Catch2 / CTest)
# ============================================================================

if(TARGET Catch2::Catch2WithMain AND NOT APPLE AND NOT WIN32)
    set(PERF_CONTRACTS_GENERATED_DIR "${CMAKE_BINARY_DIR}/benchmark/generated")
    set(PERF_CONTRACTS_HEADER "${PERF_CONTRACTS_GENERATED_DIR}/PerfContracts.gen.hpp")

    if(Python3_Interpreter_FOUND)
        add_custom_target(generate_perf_contracts
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/perf_contracts.py
                --generate-header ${PERF_CONTRACTS_HEADER}
            BYPRODUCTS ${PERF_CONTRACTS_HEADER}
            COMMENT "Syncing PerfContracts.gen.hpp from Doxygen @perf_alloc tags..."
        )
    endif()

    add_executable(benchmark_contracts
        common/AllocationHooks.cpp
        contracts/DataObjectsContracts.test.cpp
        contracts/CowViewContracts.test.cpp
        contracts/IOContracts.test.cpp
        contracts/PlottingContracts.test.cpp
    )

    if(TARGET generate_perf_contracts)
        add_dependencies(benchmark_contracts generate_perf_contracts)
    endif()

    target_link_libraries(benchmark_contracts PRIVATE
        Catch2::Catch2WithMain
        AnalogTimeSeries
        DigitalTimeSeries
        PointData
        LineData
        MaskData
        RaggedTimeSeries
        ObserverData
        TimeFrame
        Entity
        NEURALYZER_GEOMETRY
        DataManager
        DataManagerIO
        GatherResult
        CorePlotting
        SpatialIndex
    )

    target_include_directories(benchmark_contracts PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${PERF_CONTRACTS_GENERATED_DIR}"
    )

    if(ENABLE_DETAILED_TEST_DISCOVERY)
        catch_discover_tests(benchmark_contracts)
    else()
        add_test(NAME benchmark_contracts_all
            COMMAND benchmark_contracts
        )
    endif()
endif()

# ============================================================================
# Layer 2: Fast Asymptotic Scaling Benchmarks (Google Benchmark ->Complexity())
# ============================================================================

add_executable(benchmark_scaling
    scaling/DataObjectsScaling.benchmark.cpp
    scaling/IOScaling.benchmark.cpp
    scaling/PlottingScaling.benchmark.cpp
)

target_link_libraries(benchmark_scaling PRIVATE
    benchmark::benchmark_main
    AnalogTimeSeries
    DigitalTimeSeries
    PointData
    LineData
    MaskData
    RaggedTimeSeries
    ObserverData
    TimeFrame
    Entity
    NEURALYZER_GEOMETRY
    DataManagerIO
    GatherResult
    CorePlotting
    SpatialIndex
)

target_include_directories(benchmark_scaling PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(Python3_Interpreter_FOUND)
    add_custom_target(run_complexity_benchmarks
        COMMAND $<TARGET_FILE:benchmark_scaling>
            --benchmark_min_time=0.05s
            --benchmark_out=${CMAKE_BINARY_DIR}/benchmark/scaling_results.json
            --benchmark_out_format=json
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/check_complexity.py
            ${CMAKE_BINARY_DIR}/benchmark/scaling_results.json
        DEPENDS benchmark_scaling
        COMMENT "Running asymptotic complexity benchmarks and verifying Big-O contracts..."
        USES_TERMINAL
    )

    if(TARGET benchmark_contracts)
        add_custom_target(benchmark_report
            COMMAND $<TARGET_FILE:benchmark_contracts>
                --reporter xml::out=${CMAKE_BINARY_DIR}/benchmark/contracts_results.xml
                || true
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/audit_coverage.py
                --contracts-xml ${CMAKE_BINARY_DIR}/benchmark/contracts_results.xml
                --scaling-json ${CMAKE_BINARY_DIR}/benchmark/scaling_results.json
            DEPENDS benchmark_contracts
            COMMENT "Generating live DataObjects & IO performance contract scorecard..."
            USES_TERMINAL
        )
    endif()
endif()

# ============================================================================
# Layer 3: Deterministic Callgrind Instruction & Call-Count Benchmarks (Linux)
# ============================================================================

if(UNIX AND NOT APPLE)
    add_executable(benchmark_callgrind
        callgrind/RaggedCallgrind.cpp
    )

    target_link_libraries(benchmark_callgrind PRIVATE
        LineData
        RaggedTimeSeries
        TimeFrame
        Entity
        NEURALYZER_GEOMETRY
    )

    # Keep line/symbol info for callgrind_annotate even in Release (-O3) builds
    target_compile_options(benchmark_callgrind PRIVATE -g1)

    find_program(VALGRIND_EXECUTABLE valgrind)
    if(VALGRIND_EXECUTABLE AND Python3_Interpreter_FOUND)
        add_custom_target(run_callgrind_benchmarks
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/run_callgrind.py
                $<TARGET_FILE:benchmark_callgrind>
                --save ${CMAKE_BINARY_DIR}/benchmark/callgrind_results.json
            DEPENDS benchmark_callgrind
            COMMENT "Running Valgrind Callgrind instruction and call-count benchmarks..."
            USES_TERMINAL
        )
    endif()
endif()
