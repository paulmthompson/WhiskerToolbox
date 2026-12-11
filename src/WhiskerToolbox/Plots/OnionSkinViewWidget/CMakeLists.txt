find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui OpenGL OpenGLWidgets)

set(ONION_SKIN_VIEW_WIDGET_SOURCES

        Core/OnionSkinViewState.cpp
        Core/OnionSkinViewState.hpp

        Rendering/OnionSkinViewOpenGLWidget.cpp
        Rendering/OnionSkinViewOpenGLWidget.hpp

        OnionSkinViewWidgetRegistration.cpp
        OnionSkinViewWidgetRegistration.hpp

        UI/OnionSkinViewWidget.cpp
        UI/OnionSkinViewWidget.hpp
        UI/OnionSkinViewWidget.ui
        UI/OnionSkinViewPropertiesWidget.cpp
        UI/OnionSkinViewPropertiesWidget.hpp
        UI/OnionSkinViewPropertiesWidget.ui

)

add_library(OnionSkinViewWidget STATIC ${ONION_SKIN_VIEW_WIDGET_SOURCES})

set_target_properties(OnionSkinViewWidget PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

target_link_libraries(OnionSkinViewWidget PUBLIC 
    Qt6::Widgets 
    Qt6::Core 
    Qt6::Gui
    Qt6::OpenGL
    Qt6::OpenGLWidgets
)

target_link_libraries(OnionSkinViewWidget PUBLIC DataTypeEnum)
target_link_libraries(OnionSkinViewWidget PUBLIC EditorState)

target_link_libraries(OnionSkinViewWidget PRIVATE DataManager)
target_link_libraries(OnionSkinViewWidget PRIVATE WhiskerToolbox::LineData)
target_link_libraries(OnionSkinViewWidget PRIVATE WhiskerToolbox::PointData)
target_link_libraries(OnionSkinViewWidget PRIVATE WhiskerToolbox::MaskData)

target_link_libraries(OnionSkinViewWidget PRIVATE Collapsible_Widget)
target_link_libraries(OnionSkinViewWidget PRIVATE CorePlotting)
target_link_libraries(OnionSkinViewWidget PRIVATE PlottingOpenGL)
target_link_libraries(OnionSkinViewWidget PRIVATE GlyphStyleWidget)
target_link_libraries(OnionSkinViewWidget PRIVATE LineStyleControls)
target_link_libraries(OnionSkinViewWidget PRIVATE HorizontalAxisWidget)
target_link_libraries(OnionSkinViewWidget PRIVATE VerticalAxisWidget)

target_include_directories(OnionSkinViewWidget PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>" #This directory
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>" #For data manager 
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

set_target_compiler_warnings(OnionSkinViewWidget)

# Enable automoc for Qt
set_target_properties(OnionSkinViewWidget PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)
enable_whiskertoolbox_shared_qt_pch(OnionSkinViewWidget)