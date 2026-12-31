# Coverage-guided TensorDesign v2 execution, JSON/preset parsing, and cell-lineage fuzz tests

add_executable(fuzz_tensor_design_registry
    fuzz_tensor_design_registry.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/TensorDesignFuzzFixtures.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/PipelineFuzzFixtures.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/StochasticDataBuilders.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/SchemaParamSynthesizer.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/ScratchArtifactPool.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/StochasticWorkspaceSeeder.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/ContainerDigest.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/MetamorphicLineageVerifier.cpp
)

add_fuzz_test_with_instantiations(fuzz_tensor_design_registry)

target_include_directories(fuzz_tensor_design_registry
    PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/src/DataManager
        ${CMAKE_SOURCE_DIR}/tests/shared
        ${CMAKE_SOURCE_DIR}/tests/Entity
)

target_link_libraries(fuzz_tensor_design_registry
    PRIVATE
        TensorDesign
        Commands
        DataManager
        WhiskerToolbox::Entity
        WhiskerToolbox::TensorData
        ParameterSchema
        gtest
        fuzztest::fuzztest
        fuzztest::fuzztest_gtest_main
)

if(APPLE)
    target_link_libraries(fuzz_tensor_design_registry PRIVATE -Wl,-force_load,$<TARGET_FILE:TransformsV2>)
elseif(MSVC)
    target_link_options(fuzz_tensor_design_registry PRIVATE /WHOLEARCHIVE:TransformsV2)
    target_link_libraries(fuzz_tensor_design_registry PRIVATE TransformsV2)
else()
    target_link_libraries(fuzz_tensor_design_registry PRIVATE -Wl,--whole-archive TransformsV2 -Wl,--no-whole-archive)
endif()

target_compile_options(fuzz_tensor_design_registry
    PRIVATE
        -fsanitize=address
)

target_link_options(fuzz_tensor_design_registry
    PRIVATE
        -fsanitize=address
)

add_fuzz_test(fuzz_tensor_design_registry)
