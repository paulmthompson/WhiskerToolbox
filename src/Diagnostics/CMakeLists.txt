find_package(reflectcpp CONFIG REQUIRED)

add_library(Diagnostics STATIC
    Sampling/SobolSequence.hpp
    Sampling/SobolSequence.cpp
    Sampling/ParameterPerturbation.hpp
    Sampling/ParameterPerturbation.cpp
)

add_library(WhiskerToolbox::Diagnostics ALIAS Diagnostics)

# Expose src/ so consumers include as: #include "Diagnostics/Sampling/..."
target_include_directories(Diagnostics PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

target_link_libraries(Diagnostics
    PUBLIC
        WhiskerToolbox::ParameterSchema
    PRIVATE
        reflectcpp::reflectcpp
)

set_target_compiler_warnings(Diagnostics)

set_target_properties(Diagnostics PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

enable_whiskertoolbox_shared_pch(Diagnostics)
