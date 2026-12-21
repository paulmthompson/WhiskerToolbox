# Entity Static Library
# This library provides entity management, registration, and lineage tracking functionality

find_package(reflectcpp CONFIG REQUIRED)

add_library(Entity STATIC
    # Core types
    EntityId.hpp
    LazyEntityIdIndex.hpp
    ContainerIdentity.hpp
    ContainerRegistration.hpp
    EntityTypes.hpp
    IElementCoordinateResolver.hpp
    EntityRegistry.hpp
    EntityRegistry.cpp
    EntityGroupManager.hpp
    EntityGroupManager.cpp
    
    # Lineage subsystem
    Lineage/IndexMappings.hpp
    Lineage/IndexMappings.cpp
    Lineage/CouplingStencil.hpp
    Lineage/CouplingStencil.cpp
    Lineage/LineageTypes.hpp
    Lineage/LineageRegistry.hpp
    Lineage/LineageRegistry.cpp
    # Abstract lineage resolver interface and implementation
    Lineage/LineageResolver.hpp
    Lineage/LineageResolver.cpp
)

# Set up include directories
target_include_directories(Entity PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>" # For TimeFrame includes
)

# Link to TimeFrame library since EntityRegistry depends on TimeFrameIndex
# Link to ObserverData since EntityGroupManager uses observer pattern
# Link to zero-dependency DataTypeEnum for ContainerMeta::data_type
target_link_libraries(Entity PUBLIC 
    WhiskerToolbox::TimeFrame
    WhiskerToolbox::ObserverData
    DataTypeEnum
)

target_link_libraries(Entity PRIVATE
    reflectcpp::reflectcpp
)

set_target_compiler_warnings(Entity)

# Set target properties to match the main project
set_target_properties(Entity PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Add alias for consistent naming
add_library(WhiskerToolbox::Entity ALIAS Entity)

enable_whiskertoolbox_shared_pch(Entity)