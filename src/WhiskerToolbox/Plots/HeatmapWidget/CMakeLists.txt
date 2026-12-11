find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui OpenGL OpenGLWidgets)

set(HEATMAP_WIDGET_SOURCES

        Core/HeatmapDataPipeline.cpp
        Core/HeatmapDataPipeline.hpp
        Core/HeatmapState.cpp
        Core/HeatmapState.hpp

        HeatmapWidgetRegistration.cpp
        HeatmapWidgetRegistration.hpp

        Rendering/HeatmapOpenGLWidget.cpp
        Rendering/HeatmapOpenGLWidget.hpp

        UI/HeatmapWidget.cpp
        UI/HeatmapWidget.hpp
        UI/HeatmapWidget.ui
        UI/HeatmapPropertiesWidget.cpp
        UI/HeatmapPropertiesWidget.hpp
        UI/HeatmapPropertiesWidget.ui

)

add_library(HeatmapWidget STATIC ${HEATMAP_WIDGET_SOURCES})

set_target_properties(HeatmapWidget PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

target_link_libraries(HeatmapWidget PUBLIC 
    Qt6::Widgets 
    Qt6::Core 
    Qt6::Gui
    Qt6::OpenGL
    Qt6::OpenGLWidgets
)

target_link_libraries(HeatmapWidget PUBLIC DataTypeEnum)
target_link_libraries(HeatmapWidget PUBLIC EditorState)

target_link_libraries(HeatmapWidget PRIVATE Collapsible_Widget)
target_link_libraries(HeatmapWidget PRIVATE DataManager)
target_link_libraries(HeatmapWidget PRIVATE Feature_Tree_Widget)
target_link_libraries(HeatmapWidget PRIVATE PlotAlignmentWidget)
target_link_libraries(HeatmapWidget PRIVATE RelativeTimeAxisWidget)
target_link_libraries(HeatmapWidget PRIVATE VerticalAxisWidget)
target_link_libraries(HeatmapWidget PRIVATE CorePlotting)
target_link_libraries(HeatmapWidget PRIVATE NEURALYZER_GEOMETRY)
target_link_libraries(HeatmapWidget PRIVATE PlottingOpenGL)
target_link_libraries(HeatmapWidget PRIVATE PlottingSVG)
target_link_libraries(HeatmapWidget PRIVATE PlotDataExport)
target_link_libraries(HeatmapWidget PRIVATE glm::glm)
target_link_libraries(HeatmapWidget PRIVATE GatherResult)
target_link_libraries(HeatmapWidget PRIVATE EventRateEstimation)
target_link_libraries(HeatmapWidget PRIVATE RateEstimationControls)
target_link_libraries(HeatmapWidget PRIVATE ColormapControls)
target_link_libraries(HeatmapWidget PRIVATE TooltipManager)
target_link_libraries(HeatmapWidget PRIVATE WhiskerToolbox::StateManagement)
target_link_libraries(HeatmapWidget PRIVATE EventPlotWidget)
target_link_libraries(HeatmapWidget PRIVATE PSTHWidget)

target_include_directories(HeatmapWidget PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>" #This directory
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>" #For data manager 
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

set_target_compiler_warnings(HeatmapWidget)

# Enable automoc for Qt
set_target_properties(HeatmapWidget PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)
enable_whiskertoolbox_shared_qt_pch(HeatmapWidget)