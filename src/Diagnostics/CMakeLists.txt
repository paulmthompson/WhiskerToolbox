find_package(reflectcpp CONFIG REQUIRED)

add_library(DiagnosticsContracts STATIC
    Contracts/PropagatedUncertainty.hpp
    Contracts/PropagatedUncertainty.cpp
)
add_library(WhiskerToolbox::DiagnosticsContracts ALIAS DiagnosticsContracts)

target_include_directories(DiagnosticsContracts PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

target_link_libraries(DiagnosticsContracts PRIVATE
    WhiskerToolbox::TensorData
)

set_target_compiler_warnings(DiagnosticsContracts)

set_target_properties(DiagnosticsContracts PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_library(Diagnostics STATIC
    Commands/PropagateUncertainty.hpp
    Commands/PropagateUncertainty.cpp
    Commands/PropagateUncertaintyUIHints.hpp
    Consumers/UncertaintyConsumers.hpp
    Consumers/UncertaintyConsumers.cpp
    Perturbations/CoordinateShiftPerturbation.hpp
    Perturbations/CoordinateShiftPerturbation.cpp
    Perturbations/GaussianPerturbation.hpp
    Perturbations/GaussianPerturbation.cpp
    Propagation/DeltaIntervalPropagator.hpp
    Propagation/DeltaIntervalPropagator.cpp
    Propagation/MonteCarloPropagator.hpp
    Propagation/MonteCarloPropagator.cpp
    Sampling/SobolSequence.hpp
    Sampling/SobolSequence.cpp
    Sampling/ParameterPerturbation.hpp
    Sampling/ParameterPerturbation.cpp
    ShadowDag/CompiledShadowDag.hpp
    ShadowDag/CompiledShadowDag.cpp
    Uncertainty/UncertaintyStore.hpp
    Uncertainty/UncertaintyStore.cpp
    register_diagnostics_commands.hpp
    register_diagnostics_commands.cpp
)

add_library(WhiskerToolbox::Diagnostics ALIAS Diagnostics)

# Expose src/ so consumers include as: #include "Diagnostics/Sampling/..."
target_include_directories(Diagnostics PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

target_link_libraries(Diagnostics
    PUBLIC
        Commands
        WhiskerToolbox::DiagnosticsContracts
        WhiskerToolbox::Entity
        WhiskerToolbox::ParameterSchema
    PRIVATE
        DataManager
        TransformsV2
        WhiskerToolbox::TensorDesign
        WhiskerToolbox::TensorData
        WhiskerToolbox::AnalogTimeSeries
        WhiskerToolbox::PointData
        WhiskerToolbox::DigitalTimeSeries
        WhiskerToolbox::LineData
        WhiskerToolbox::MaskData
        reflectcpp::reflectcpp
)

set_target_compiler_warnings(Diagnostics)

set_target_properties(Diagnostics PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

enable_whiskertoolbox_shared_pch(Diagnostics)
