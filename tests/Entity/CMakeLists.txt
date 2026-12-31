if (APPLE)
    message(STATUS "Testing Currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing Currently not supported on Windows")
    return()
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

add_executable(test_entity
    test_entity_registry.cpp
    test_entity_types.cpp
    test_lazy_entity_id_index.cpp
    test_time_entity.cpp

    ${CMAKE_SOURCE_DIR}/src/Entity/EntityGroupManager.test.cpp

    ${CMAKE_SOURCE_DIR}/src/Entity/Lineage/IndexMappings.test.cpp
    ${CMAKE_SOURCE_DIR}/src/Entity/Lineage/CouplingStencil.test.cpp
    ${CMAKE_SOURCE_DIR}/src/Entity/Lineage/ProvenanceDag.test.cpp
)

target_link_libraries(test_entity PRIVATE 
    Catch2::Catch2WithMain 
    WhiskerToolbox::Entity
    WhiskerToolbox::TimeFrame
)

target_include_directories(test_entity PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataManager>"
)

if (APPLE)
    set_target_properties(test_entity PROPERTIES
        BUILD_RPATH "${CMAKE_BINARY_DIR};${CMAKE_BINARY_DIR}/_deps/catch2-build/src"
        INSTALL_RPATH "@executable_path/../Frameworks"
    )
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()

if (WIN32)
    catch_discover_tests(test_entity
        DL_PATHS
        "$ENV{PATH}"
        "${CMAKE_BINARY_DIR}"
    )
else()
    catch_discover_tests(test_entity)
endif()

set_target_compiler_warnings(test_entity)

enable_whiskertoolbox_shared_test_pch(test_entity)

# Contract-based Entity & Lineage verification harness (ShadowOracle v2 + EntityInvariantChecker)
add_executable(test_entity_state_machine
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/FuzzCampaignEnv.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/SwarmSubsetSampler.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/StochasticDataBuilders.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/StochasticWorkspaceSeeder.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/SchemaParamSynthesizer.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/ScratchArtifactPool.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/PipelineFuzzFixtures.cpp
    ${CMAKE_SOURCE_DIR}/tests/shared/stochastic/TensorDesignFuzzFixtures.cpp
    oracle_v2/IdentitySnapshot.cpp
    oracle_v2/IdentitySnapshot.test.cpp
    oracle_v2/IdentityContractVerifier.cpp
    oracle_v2/IdentityContractVerifier.test.cpp
    oracle_v2/ContainerDigest.cpp
    oracle_v2/CowViewIsolationVerifier.cpp
    oracle_v2/CowViewIsolationVerifier.test.cpp
    oracle_v2/MethodTableFuzzer.cpp
    oracle_v2/method_tables/PointsMethodTable.cpp
    oracle_v2/method_tables/LinesMethodTable.cpp
    oracle_v2/method_tables/MasksMethodTable.cpp
    oracle_v2/method_tables/DigitalEventMethodTable.cpp
    oracle_v2/method_tables/DigitalIntervalMethodTable.cpp
    oracle_v2/method_tables/AnalogMethodTable.cpp
    oracle_v2/method_tables/TensorMethodTable.cpp
    oracle_v2/DataObjectMethodTable.test.cpp
    oracle_v2/KnownBugsRegression.test.cpp
    oracle_v2/CommandFuzzCatalog.cpp
    oracle_v2/TransformFuzzCatalog.cpp
    oracle_v2/ScratchPipelineSynthesizer.cpp
    oracle_v2/CommandContractGuard.cpp
    oracle_v2/RegistryCommandFuzzer.cpp
    oracle_v2/RegistryCommandFuzzer.test.cpp
    oracle_v2/MetamorphicLineageVerifier.cpp
    oracle_v2/MetamorphicLineageVerifier.test.cpp
    oracle_v2/MetamorphicUncertaintyVerifier.cpp
    oracle_v2/MetamorphicUncertaintyVerifier.test.cpp
    oracle_v2/FuzzActionStreamInterpreter.cpp
    oracle_v2/FuzzActionStreamInterpreter.test.cpp
    oracle_v2/LineageScalingGate.test.cpp
    oracle_v2/TransformFuzzCoverage.test.cpp
    oracle_v2/TensorDesignFuzzCoverage.test.cpp
)

target_link_libraries(test_entity_state_machine PRIVATE
    Catch2::Catch2WithMain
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
)

if(APPLE)
    target_link_libraries(test_entity_state_machine PRIVATE
        -Wl,-force_load,$<TARGET_FILE:DataSynthesizer>
        -Wl,-force_load,$<TARGET_FILE:TransformsV2>
    )
elseif(MSVC)
    target_link_options(test_entity_state_machine PRIVATE
        /WHOLEARCHIVE:DataSynthesizer
        /WHOLEARCHIVE:TransformsV2
    )
    target_link_libraries(test_entity_state_machine PRIVATE DataSynthesizer TransformsV2)
else()
    target_link_libraries(test_entity_state_machine PRIVATE
        -Wl,--whole-archive DataSynthesizer TransformsV2 -Wl,--no-whole-archive
    )
endif()

target_include_directories(test_entity_state_machine PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DataManager>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/tests/shared>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
)

catch_discover_tests(test_entity_state_machine)

set_target_compiler_warnings(test_entity_state_machine)
enable_whiskertoolbox_shared_test_pch(test_entity_state_machine)