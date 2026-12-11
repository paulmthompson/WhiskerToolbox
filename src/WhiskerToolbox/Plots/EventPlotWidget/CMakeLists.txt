find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui OpenGL OpenGLWidgets)

set(EVENT_PLOT_WIDGET_SOURCES

        Core/EventPlotState.cpp
        Core/EventPlotState.hpp

        Rendering/EventPlotOpenGLWidget.cpp
        Rendering/EventPlotOpenGLWidget.hpp

        EventPlotWidgetRegistration.cpp
        EventPlotWidgetRegistration.hpp

        UI/EventPlotWidget.cpp
        UI/EventPlotWidget.hpp
        UI/EventPlotWidget.ui
        UI/EventPlotPropertiesWidget.cpp
        UI/EventPlotPropertiesWidget.hpp
        UI/EventPlotPropertiesWidget.ui

)

add_library(EventPlotWidget STATIC ${EVENT_PLOT_WIDGET_SOURCES})

set_target_properties(EventPlotWidget PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

target_link_libraries(EventPlotWidget PUBLIC 
    Qt6::Widgets 
    Qt6::Core 
    Qt6::Gui
    Qt6::OpenGL
    Qt6::OpenGLWidgets
)

target_link_libraries(EventPlotWidget PUBLIC DataTypeEnum)
target_link_libraries(EventPlotWidget PUBLIC EditorState)

target_link_libraries(EventPlotWidget PRIVATE DataManager)
target_link_libraries(EventPlotWidget PRIVATE GlyphStyleWidget)
target_link_libraries(EventPlotWidget PRIVATE PlotAlignmentWidget)
target_link_libraries(EventPlotWidget PRIVATE RelativeTimeAxisWidget)
target_link_libraries(EventPlotWidget PRIVATE TooltipManager)
target_link_libraries(EventPlotWidget PRIVATE VerticalAxisWidget)
target_link_libraries(EventPlotWidget PRIVATE CorePlotting)
target_link_libraries(EventPlotWidget PRIVATE NEURALYZER_GEOMETRY)
target_link_libraries(EventPlotWidget PRIVATE PlottingOpenGL)
target_link_libraries(EventPlotWidget PRIVATE PlottingSVG)
target_link_libraries(EventPlotWidget PRIVATE Collapsible_Widget)
target_link_libraries(EventPlotWidget PRIVATE glm::glm)
target_link_libraries(EventPlotWidget PRIVATE GatherResult)
target_link_libraries(EventPlotWidget PRIVATE PlotDataExport)
target_link_libraries(EventPlotWidget PRIVATE CoreUtilities)
target_link_libraries(EventPlotWidget PRIVATE WhiskerToolbox::StateManagement)
target_link_libraries(EventPlotWidget PRIVATE spdlog::spdlog_header_only)
target_link_libraries(EventPlotWidget PRIVATE TransformsV2)

target_include_directories(EventPlotWidget PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>" #This directory
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>" #For data manager 
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

set_target_compiler_warnings(EventPlotWidget)

# Enable automoc for Qt
set_target_properties(EventPlotWidget PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)
enable_whiskertoolbox_shared_qt_pch(EventPlotWidget)