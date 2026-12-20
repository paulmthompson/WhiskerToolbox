

set(ragged_time_series_sources
    src/RaggedTimeSeries.cpp
    include/RaggedTimeSeries/RaggedTimeSeries.hpp
    include/RaggedTimeSeries/storage/LazyRaggedStorage.hpp
    include/RaggedTimeSeries/storage/OwningRaggedStorage.hpp
    include/RaggedTimeSeries/storage/RaggedStorage.hpp
    include/RaggedTimeSeries/storage/RaggedStorageBase.hpp
    include/RaggedTimeSeries/storage/RaggedStorageCache.hpp
    include/RaggedTimeSeries/storage/ViewRaggedStorage.hpp
)

add_library(RaggedTimeSeries STATIC ${ragged_time_series_sources})
set_target_properties(RaggedTimeSeries PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(RaggedTimeSeries PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>"
)

target_link_libraries(RaggedTimeSeries PUBLIC
    NEURALYZER_GEOMETRY
    WhiskerToolbox::ObserverData
    TimeFrame
    Entity
    DataTypeTraits
)

set_target_compiler_warnings(RaggedTimeSeries)

add_library(WhiskerToolbox::RaggedTimeSeries ALIAS RaggedTimeSeries)

enable_whiskertoolbox_shared_pch(RaggedTimeSeries)