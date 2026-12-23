add_library(RaggedTimeSeries INTERFACE)

target_include_directories(RaggedTimeSeries INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>"
)

target_link_libraries(RaggedTimeSeries INTERFACE
    WhiskerToolbox::ObserverData
    TimeFrame
    Entity
    DataTypeTraits
)

add_library(WhiskerToolbox::RaggedTimeSeries ALIAS RaggedTimeSeries)

add_library(SpatialRaggedTimeSeries INTERFACE)

target_include_directories(SpatialRaggedTimeSeries INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>"
)

target_link_libraries(SpatialRaggedTimeSeries INTERFACE
    RaggedTimeSeries
    NEURALYZER_GEOMETRY
)

add_library(WhiskerToolbox::SpatialRaggedTimeSeries ALIAS SpatialRaggedTimeSeries)
