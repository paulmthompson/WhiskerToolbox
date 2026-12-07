include(FetchContent)

# Disable Google Benchmark's own test suite
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "Disable benchmark tests" FORCE)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "Disable benchmark gtest tests" FORCE)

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
    add_executable(benchmark_contracts
        common/AllocationHooks.cpp
        contracts/DataObjectsContracts.test.cpp
        contracts/IOContracts.test.cpp
        contracts/PlottingContracts.test.cpp
    )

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
endif()
