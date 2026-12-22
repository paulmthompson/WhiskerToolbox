
find_package(OpenCV CONFIG REQUIRED)

find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui)

find_package(spdlog CONFIG REQUIRED)


set(MEDIA_WIDGET_SOURCES

    MediaWidgetRegistration.hpp
    MediaWidgetRegistration.cpp

    Core/MediaWidgetState.hpp
    Core/MediaWidgetState.cpp
    Core/MediaWidgetStateData.hpp
    Core/MediaSceneDiagnostics.hpp
    Core/Media_KeymapActions.hpp
    Core/Media_KeymapActions.cpp
    Core/LineDrawOperations.hpp
    Core/LineDrawOperations.cpp
    Core/LineEditOperations.hpp
    Core/LineEditOperations.cpp

    Rendering/Media_Window/Media_Window.hpp
    Rendering/Media_Window/Media_Window.cpp

    UI/Media_Widget.hpp
    UI/Media_Widget.cpp
    UI/Media_Widget.ui
    UI/MediaPropertiesWidget.hpp
    UI/MediaPropertiesWidget.cpp
    UI/MediaPropertiesWidget.ui

    UI/MediaDebugPanel.hpp
    UI/MediaDebugPanel.cpp

    UI/CanvasCoord_Widget.hpp
    UI/CanvasCoord_Widget.cpp

    UI/MediaRulerViewport.hpp

    UI/Rulers/RulerCornerWidget.hpp
    UI/Rulers/RulerCornerWidget.cpp
    UI/Rulers/MediaRuler_Widget.hpp
    UI/Rulers/MediaRuler_Widget.cpp

    UI/Tools/MediaToolId.hpp
    UI/Tools/MediaToolIcons.hpp
    UI/Tools/MediaToolStrip_Widget.hpp
    UI/Tools/MediaToolStrip_Widget.cpp
    UI/Tools/MediaToolOptionsBar_Widget.hpp
    UI/Tools/MediaToolOptionsBar_Widget.cpp
    UI/Tools/ToolOptionsLayoutHelpers.hpp
    UI/Tools/SelectToolOptions_Widget.hpp
    UI/Tools/SelectToolOptions_Widget.cpp
    UI/Tools/PenToolOptions_Widget.hpp
    UI/Tools/PenToolOptions_Widget.cpp
    UI/Tools/PenToolOptions_Widget.ui
    UI/Tools/EraserToolOptions_Widget.hpp
    UI/Tools/EraserToolOptions_Widget.cpp
    UI/Tools/EraserToolOptions_Widget.ui
    UI/Tools/SmoothToolOptions_Widget.hpp
    UI/Tools/SmoothToolOptions_Widget.cpp
    UI/Tools/SmoothToolOptions_Widget.ui

    Selection/MediaSelectionHit.hpp
    Selection/MediaSelectToolController.hpp
    Selection/MediaSelectToolController.cpp

    UI/SubWidgets/MediaProcessing_Widget/MediaProcessing_Widget.cpp
    UI/SubWidgets/MediaProcessing_Widget/MediaProcessing_Widget.hpp
    UI/SubWidgets/MediaProcessing_Widget/MediaProcessing_Widget.ui
    UI/SubWidgets/MediaProcessing_Widget/ProcessingOptions/MagicEraserWidget.cpp
    UI/SubWidgets/MediaProcessing_Widget/ProcessingOptions/MagicEraserWidget.hpp

    UI/SubWidgets/MediaMask_Widget/MediaMask_Widget.hpp
    UI/SubWidgets/MediaMask_Widget/MediaMask_Widget.cpp
    UI/SubWidgets/MediaMask_Widget/MediaMask_Widget.ui
    UI/SubWidgets/MediaMask_Widget/SelectionWidgets/MaskNoneSelectionWidget.cpp
    UI/SubWidgets/MediaMask_Widget/SelectionWidgets/MaskNoneSelectionWidget.hpp
    UI/SubWidgets/MediaMask_Widget/SelectionWidgets/MaskNoneSelectionWidget.ui
    UI/SubWidgets/MediaMask_Widget/SelectionWidgets/MaskBrushSelectionWidget.cpp
    UI/SubWidgets/MediaMask_Widget/SelectionWidgets/MaskBrushSelectionWidget.hpp
    UI/SubWidgets/MediaMask_Widget/SelectionWidgets/MaskBrushSelectionWidget.ui
    UI/SubWidgets/MediaMask_Widget/MaskDilationWidget/MaskDilationWidget.cpp
    UI/SubWidgets/MediaMask_Widget/MaskDilationWidget/MaskDilationWidget.hpp
    UI/SubWidgets/MediaMask_Widget/MaskDilationWidget/MaskDilationWidget.ui
    UI/SubWidgets/MediaPoint_Widget/MediaPoint_Widget.hpp
    UI/SubWidgets/MediaPoint_Widget/MediaPoint_Widget.cpp
    UI/SubWidgets/MediaPoint_Widget/MediaPoint_Widget.ui

    UI/SubWidgets/MediaTensor_Widget/MediaTensor_Widget.hpp
    UI/SubWidgets/MediaTensor_Widget/MediaTensor_Widget.cpp
    UI/SubWidgets/MediaTensor_Widget/MediaTensor_Widget.ui
    UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.hpp
    UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.cpp
    UI/SubWidgets/MediaLine_Widget/MediaLine_Widget.ui
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineNoneSelectionWidget.cpp
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineNoneSelectionWidget.hpp
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineNoneSelectionWidget.ui
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineAddSelectionWidget.cpp
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineAddSelectionWidget.hpp
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineAddSelectionWidget.ui
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineEraseSelectionWidget.cpp
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineEraseSelectionWidget.hpp
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineEraseSelectionWidget.ui
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineDrawAllFramesSelectionWidget.cpp
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineDrawAllFramesSelectionWidget.hpp
    UI/SubWidgets/MediaLine_Widget/SelectionWidgets/LineDrawAllFramesSelectionWidget.ui

    UI/SubWidgets/MediaInterval_Widget/MediaInterval_Widget.hpp
    UI/SubWidgets/MediaInterval_Widget/MediaInterval_Widget.cpp
    UI/SubWidgets/MediaInterval_Widget/MediaInterval_Widget.ui
    UI/SubWidgets/MediaInterval_Widget/StyleWidgets/BoxIntervalStyle_Widget.hpp
    UI/SubWidgets/MediaInterval_Widget/StyleWidgets/BoxIntervalStyle_Widget.cpp
    UI/SubWidgets/MediaInterval_Widget/StyleWidgets/BoxIntervalStyle_Widget.ui
    UI/SubWidgets/MediaInterval_Widget/StyleWidgets/BorderIntervalStyle_Widget.hpp
    UI/SubWidgets/MediaInterval_Widget/StyleWidgets/BorderIntervalStyle_Widget.cpp
    UI/SubWidgets/MediaInterval_Widget/StyleWidgets/BorderIntervalStyle_Widget.ui

    UI/SubWidgets/MediaText_Widget/MediaText_Widget.hpp
    UI/SubWidgets/MediaText_Widget/MediaText_Widget.cpp
    UI/SubWidgets/MediaText_Widget/MediaText_Widget.ui

    UI/SubWidgets/MouseBrush_Widget/MouseBrush_Widget.hpp
    UI/SubWidgets/MouseBrush_Widget/MouseBrush_Widget.cpp
    UI/SubWidgets/MouseBrush_Widget/MouseBrush_Widget.ui

    DisplayOptionsRegistry.hpp
    DisplayOptionsRegistry.cpp
    DisplayOptions/DisplayOptions.hpp
    DisplayOptions/CoordinateTypes.hpp
)

add_library(Media_Widget STATIC ${MEDIA_WIDGET_SOURCES})

set_target_properties(Media_Widget PROPERTIES
    AUTOUIC ON
    AUTOMOC ON
)

target_link_libraries(Media_Widget PUBLIC Qt6::Widgets)
target_link_libraries(Media_Widget PUBLIC EditorState)

target_link_libraries(Media_Widget PRIVATE DataManager)
target_link_libraries(Media_Widget PRIVATE Commands)
target_link_libraries(Media_Widget PRIVATE WhiskerToolbox::AnalogTimeSeries)
target_link_libraries(Media_Widget PRIVATE WhiskerToolbox::DigitalTimeSeries)
target_link_libraries(Media_Widget PRIVATE WhiskerToolbox::PointData)
target_link_libraries(Media_Widget PRIVATE WhiskerToolbox::LineData)
target_link_libraries(Media_Widget PRIVATE WhiskerToolbox::MaskData)
target_link_libraries(Media_Widget PRIVATE WhiskerToolbox::MediaData)
target_link_libraries(Media_Widget PRIVATE WhiskerToolbox::TensorData)

target_link_libraries(Media_Widget PUBLIC NEURALYZER_GEOMETRY)
target_link_libraries(Media_Widget PUBLIC WhiskerToolbox::CoreMath)

target_link_libraries(Media_Widget PRIVATE Feature_Table_Widget)
target_link_libraries(Media_Widget PRIVATE ColorAlphaControls)
target_link_libraries(Media_Widget PRIVATE Collapsible_Widget)
target_link_libraries(Media_Widget PRIVATE HorizontalAxisWidget)
target_link_libraries(Media_Widget PRIVATE VerticalAxisWidget)
target_link_libraries(Media_Widget PRIVATE AutoParamWidget)
target_link_libraries(Media_Widget PRIVATE GlyphStyleWidget)
target_link_libraries(Media_Widget PRIVATE LineStyleControls)
target_link_libraries(Media_Widget PRIVATE WhiskerToolbox::MediaProcessingPipeline)
target_link_libraries(Media_Widget PRIVATE GroupManagementWidget)
target_link_libraries(Media_Widget PRIVATE GroupContextMenu)
target_link_libraries(Media_Widget PRIVATE KeymapSystem)
target_link_libraries(Media_Widget PRIVATE spdlog::spdlog)
target_link_libraries(Media_Widget PRIVATE opencv_core opencv_imgproc opencv_imgcodecs opencv_photo)

target_link_libraries(Media_Widget PUBLIC CoreUtilities) # Color in header
target_link_libraries(Media_Widget PUBLIC ImageProcessing) # Display options in header
target_link_libraries(Media_Widget PUBLIC CorePlotting) # GlyphType in DisplayOptions header

target_include_directories(Media_Widget PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

set_target_compiler_warnings(Media_Widget)

enable_whiskertoolbox_shared_qt_pch(Media_Widget)