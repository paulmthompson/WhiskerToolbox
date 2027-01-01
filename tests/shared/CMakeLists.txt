# Shared framework-agnostic stochastic fuzzing & fixture utilities for Catch2 and FuzzTest suites.
# Compiled once as a static library instead of being recompiled per test/fuzz executable.
add_library(test_stochastic_helpers STATIC
    stochastic/FuzzCampaignEnv.cpp
    stochastic/SwarmSubsetSampler.cpp
    stochastic/StochasticDataBuilders.cpp
    stochastic/StochasticWorkspaceSeeder.cpp
    stochastic/SchemaParamSynthesizer.cpp
    stochastic/ScratchArtifactPool.cpp
    stochastic/PipelineFuzzFixtures.cpp
    stochastic/TensorDesignFuzzFixtures.cpp
)

target_include_directories(test_stochastic_helpers
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DataManager>"
)

target_link_libraries(test_stochastic_helpers
    PUBLIC
        Commands
        DataManager
        WhiskerToolbox::TensorDesign
        WhiskerToolbox::ParameterSchema
        WhiskerToolbox::Entity
        WhiskerToolbox::TimeFrame
        WhiskerToolbox::PointData
        WhiskerToolbox::LineData
        WhiskerToolbox::MaskData
        WhiskerToolbox::DigitalTimeSeries
        WhiskerToolbox::AnalogTimeSeries
        WhiskerToolbox::TensorData
        NEURALYZER_GEOMETRY
        TransformsV2
)

set_target_compiler_warnings(test_stochastic_helpers)
