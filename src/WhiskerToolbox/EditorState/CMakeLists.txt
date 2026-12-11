# EditorState Library
# Provides the core infrastructure for widget state management,
# inter-widget communication, and workspace serialization.

find_package(Qt6 REQUIRED COMPONENTS Core Widgets)
find_package(reflectcpp CONFIG REQUIRED)

set(EDITOR_STATE_SOURCES
    ContextAction.hpp
    DataFocusAware.hpp
    EditorRegistry.cpp
    EditorRegistry.hpp
    EditorState.cpp
    EditorState.hpp
    OperationContext.cpp
    OperationContext.hpp
    OperationResult.hpp
    SelectionContext.cpp
    SelectionContext.hpp
    StrongTypes.hpp
    ZoneTypes.hpp
)

add_library(EditorState STATIC ${EDITOR_STATE_SOURCES})

set_target_properties(EditorState PROPERTIES
    AUTOUIC ON
    AUTOMOC ON
)

target_link_libraries(EditorState
    PUBLIC
        Qt6::Core
        Qt6::Widgets
        reflectcpp::reflectcpp
        TimeFrame
        WhiskerToolbox::TimeController
)

target_include_directories(EditorState
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

add_library(WhiskerToolbox::EditorState ALIAS EditorState)

set_target_compiler_warnings(EditorState)

enable_whiskertoolbox_shared_qt_pch(EditorState)