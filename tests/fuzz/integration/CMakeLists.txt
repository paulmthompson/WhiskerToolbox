# Integration fuzz tests for complex workflows

# Workspace/EditorRegistry serialization fuzz tests (Phase 3)
add_subdirectory(workspace)

# Transform Pipeline fuzz test
add_executable(fuzz_transform_pipeline
    fuzz_transform_pipeline.cpp
)

add_fuzz_test_with_instantiations(fuzz_transform_pipeline)

target_link_libraries(fuzz_transform_pipeline
    PRIVATE
        DataManager
        gtest
        gmock
        fuzztest::fuzztest
        fuzztest::fuzztest_gtest_main
)

# Add AddressSanitizer for better bug detection
# Note: Do NOT use -fsanitize=fuzzer here - FuzzTest uses GoogleTest mode
target_compile_options(fuzz_transform_pipeline
    PRIVATE
        -fsanitize=address
)

target_link_options(fuzz_transform_pipeline
    PRIVATE
        -fsanitize=address
)

# Register with gtest discovery
add_fuzz_test(fuzz_transform_pipeline)

# TensorDesign registry composition fuzz test
add_subdirectory(TensorDesign)

# TransformsV2 coverage-guided pipeline execution fuzz test
add_subdirectory(TransformsV2)

# ShadowOracle v2 shrinkable multi-step state-machine fuzz test
add_executable(fuzz_shadow_oracle_v2
    fuzz_shadow_oracle_v2.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/FuzzCampaignEnv.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/SwarmSubsetSampler.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/StochasticDataBuilders.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/StochasticWorkspaceSeeder.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/SchemaParamSynthesizer.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/ScratchArtifactPool.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/PipelineFuzzFixtures.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/TensorDesignFuzzFixtures.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/IdentitySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/IdentityContractVerifier.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/ContainerDigest.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/CowViewIsolationVerifier.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/MethodTableFuzzer.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/method_tables/PointsMethodTable.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/method_tables/LinesMethodTable.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/method_tables/MasksMethodTable.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/method_tables/DigitalEventMethodTable.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/method_tables/DigitalIntervalMethodTable.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/method_tables/AnalogMethodTable.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/method_tables/TensorMethodTable.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/CommandFuzzCatalog.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/TransformFuzzCatalog.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/ScratchPipelineSynthesizer.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/CommandContractGuard.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/RegistryCommandFuzzer.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/MetamorphicLineageVerifier.cpp
    ${CMAKE_SOURCE_DIR}/tests/Entity/oracle_v2/FuzzActionStreamInterpreter.cpp
)

add_fuzz_test_with_instantiations(fuzz_shadow_oracle_v2)

target_include_directories(fuzz_shadow_oracle_v2
    PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/src/DataManager
        ${CMAKE_SOURCE_DIR}/tests/shared
        ${CMAKE_SOURCE_DIR}/tests/Entity
)

target_link_libraries(fuzz_shadow_oracle_v2
    PRIVATE
        Commands
        DataManager
        WhiskerToolbox::Diagnostics
        WhiskerToolbox::TensorDesign
        WhiskerToolbox::ParameterSchema
        WhiskerToolbox::Entity
        WhiskerToolbox::TimeController
        WhiskerToolbox::TimeFrame
        WhiskerToolbox::PointData
        WhiskerToolbox::LineData
        WhiskerToolbox::MaskData
        WhiskerToolbox::DigitalTimeSeries
        WhiskerToolbox::AnalogTimeSeries
        WhiskerToolbox::TensorData
        NEURALYZER_GEOMETRY
        gtest
        fuzztest::fuzztest
        fuzztest::fuzztest_gtest_main
)

if(APPLE)
    target_link_libraries(fuzz_shadow_oracle_v2 PRIVATE
        -Wl,-force_load,$<TARGET_FILE:DataSynthesizer>
        -Wl,-force_load,$<TARGET_FILE:TransformsV2>
    )
elseif(MSVC)
    target_link_options(fuzz_shadow_oracle_v2 PRIVATE
        /WHOLEARCHIVE:DataSynthesizer
        /WHOLEARCHIVE:TransformsV2
    )
    target_link_libraries(fuzz_shadow_oracle_v2 PRIVATE DataSynthesizer TransformsV2)
else()
    target_link_libraries(fuzz_shadow_oracle_v2 PRIVATE
        -Wl,--whole-archive DataSynthesizer TransformsV2 -Wl,--no-whole-archive
    )
endif()

target_compile_options(fuzz_shadow_oracle_v2
    PRIVATE
        -fsanitize=address
)

target_link_options(fuzz_shadow_oracle_v2
    PRIVATE
        -fsanitize=address
)

add_fuzz_test(fuzz_shadow_oracle_v2)
