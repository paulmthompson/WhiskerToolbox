find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui)

set(TRIAGE_SESSION_WIDGET_SOURCES
        Core/TriageSessionState.hpp
        Core/TriageSessionState.cpp
        UI/CommandPickerDialog.hpp
        UI/CommandPickerDialog.cpp
        UI/CommandRowWidget.hpp
        UI/CommandRowWidget.cpp
        UI/GuidedPipelineEditor.hpp
        UI/GuidedPipelineEditor.cpp
        UI/TriageSessionProperties_Widget.hpp
        UI/TriageSessionProperties_Widget.cpp
        TriageSessionWidgetRegistration.hpp
        TriageSessionWidgetRegistration.cpp
)

qt_add_library(TriageSession_Widget STATIC ${TRIAGE_SESSION_WIDGET_SOURCES})

set_target_properties(TriageSession_Widget PROPERTIES
    AUTOUIC ON
    AUTOMOC ON
)

target_include_directories(TriageSession_Widget PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>"
)

target_link_libraries(TriageSession_Widget PUBLIC
        Qt6::Widgets
        Qt6::Core
        Qt6::Gui
)

target_link_libraries(TriageSession_Widget PUBLIC EditorState)
target_link_libraries(TriageSession_Widget PUBLIC Commands)

target_link_libraries(TriageSession_Widget PRIVATE DataManager)
target_link_libraries(TriageSession_Widget PRIVATE WhiskerToolbox::DigitalTimeSeries)
target_link_libraries(TriageSession_Widget PRIVATE WhiskerToolbox::StateManagement)
target_link_libraries(TriageSession_Widget PRIVATE WhiskerToolbox::TriageSession)
target_link_libraries(TriageSession_Widget PRIVATE AutoParamWidget)


set_target_compiler_warnings(TriageSession_Widget)

enable_whiskertoolbox_shared_qt_pch(TriageSession_Widget)