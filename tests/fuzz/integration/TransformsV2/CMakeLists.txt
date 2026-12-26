# Coverage-guided TransformsV2::TransformPipeline execution fuzz tests

add_executable(fuzz_transforms_v2_execution
    fuzz_transforms_v2_execution.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/PipelineFuzzFixtures.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/StochasticDataBuilders.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/SchemaParamSynthesizer.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/ScratchArtifactPool.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/StochasticWorkspaceSeeder.cpp
)

add_fuzz_test_with_instantiations(fuzz_transforms_v2_execution)

target_include_directories(fuzz_transforms_v2_execution
    PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/tests/shared
)

target_link_libraries(fuzz_transforms_v2_execution
    PRIVATE
        DataManager
        WhiskerToolbox::TensorData
        ParameterSchema
        gtest
        fuzztest::fuzztest
        fuzztest::fuzztest_gtest_main
)

if(APPLE)
    target_link_libraries(fuzz_transforms_v2_execution PRIVATE -Wl,-force_load,$<TARGET_FILE:TransformsV2>)
elseif(MSVC)
    target_link_options(fuzz_transforms_v2_execution PRIVATE /WHOLEARCHIVE:TransformsV2)
    target_link_libraries(fuzz_transforms_v2_execution PRIVATE TransformsV2)
else()
    target_link_libraries(fuzz_transforms_v2_execution PRIVATE -Wl,--whole-archive TransformsV2 -Wl,--no-whole-archive)
endif()

target_compile_options(fuzz_transforms_v2_execution
    PRIVATE
        -fsanitize=address
)

target_link_options(fuzz_transforms_v2_execution
    PRIVATE
        -fsanitize=address
)

add_fuzz_test(fuzz_transforms_v2_execution)
