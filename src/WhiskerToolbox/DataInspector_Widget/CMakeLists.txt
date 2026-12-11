find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui)

# =============================================================================
# DataViews — lightweight, DataManager-optional view widgets & table models
# Shared by DataInspector_Widget and DataImport_Widget without pulling in
# heavy property-inspector dependencies (TransformsV2, DeepLearning, etc.).
# =============================================================================
set(DATA_VIEWS_SOURCES
        # View interface, base, utilities, and factory
        Inspectors/IDataView.hpp
        Inspectors/BaseDataView.hpp
        Inspectors/BaseDataView.cpp
        Inspectors/DataViewUtils.hpp
        Inspectors/ViewFactory.hpp
        Inspectors/ViewFactory.cpp
        utils/InspectorTableSort.hpp

        # Type-specific views and table models
        AnalogTimeSeries/AnalogTimeSeriesDataView.hpp
        AnalogTimeSeries/AnalogTimeSeriesDataView.cpp

        DigitalEventSeries/EventTableModel.hpp
        DigitalEventSeries/EventTableModel.cpp
        DigitalEventSeries/DigitalEventSeriesDataView.hpp
        DigitalEventSeries/DigitalEventSeriesDataView.cpp

        DigitalIntervalSeries/IntervalTableModel.hpp
        DigitalIntervalSeries/IntervalTableModel.cpp
        DigitalIntervalSeries/DigitalIntervalSeriesDataView.hpp
        DigitalIntervalSeries/DigitalIntervalSeriesDataView.cpp

        ImageData/ImageTableModel.hpp
        ImageData/ImageTableModel.cpp
        ImageData/ImageDataView.hpp
        ImageData/ImageDataView.cpp

        LineData/LineTableModel.hpp
        LineData/LineTableModel.cpp
        LineData/LineTableView.hpp
        LineData/LineTableView.cpp

        MaskData/MaskTableModel.hpp
        MaskData/MaskTableModel.cpp
        MaskData/MaskTableView.hpp
        MaskData/MaskTableView.cpp

        PointData/PointTableModel.hpp
        PointData/PointTableModel.cpp
        PointData/PointTableView.hpp
        PointData/PointTableView.cpp

        TensorData/TensorTableModel.hpp
        TensorData/TensorTableModel.cpp
        TensorData/TensorDataView.hpp
        TensorData/TensorDataView.cpp

        TimeFrameData/TimeFrameTableModel.hpp
        TimeFrameData/TimeFrameTableModel.cpp
        TimeFrameData/TimeFrameDataView.hpp
        TimeFrameData/TimeFrameDataView.cpp
)

add_library(DataViews STATIC ${DATA_VIEWS_SOURCES})
add_library(WhiskerToolbox::DataViews ALIAS DataViews)

set_target_properties(DataViews PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

target_link_libraries(DataViews
        PUBLIC
            Qt6::Widgets
            Qt6::Core
            Qt6::Gui
            DataTypeEnum
            TimeFrame
            Entity
        PRIVATE
            DataManager
            WhiskerToolbox::AnalogTimeSeries
            WhiskerToolbox::DigitalTimeSeries
            WhiskerToolbox::LineData
            WhiskerToolbox::MaskData
            WhiskerToolbox::MediaData
            WhiskerToolbox::PointData
            WhiskerToolbox::TensorData
            GroupManagementWidget
)

target_include_directories(DataViews PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

set_target_compiler_warnings(DataViews)
enable_whiskertoolbox_shared_qt_pch(DataViews)

# =============================================================================
# DataInspector_Widget — Properties inspectors, state, and registration
# =============================================================================
set(DATA_INSPECTOR_WIDGET_SOURCES
        DataInspectorState.hpp
        DataInspectorState.cpp
        DataInspectorWidgetRegistration.hpp
        DataInspectorWidgetRegistration.cpp
        DataInspectorPropertiesWidget.hpp
        DataInspectorPropertiesWidget.cpp
        DataInspectorPropertiesWidget.ui
        DataInspectorViewWidget.hpp
        DataInspectorViewWidget.cpp
        DataInspectorViewWidget.ui

        # Inspector interface, base, and factory
        Inspectors/IDataInspector.hpp
        Inspectors/BaseInspector.hpp
        Inspectors/BaseInspector.cpp
        Inspectors/InspectorFactory.hpp
        Inspectors/InspectorFactory.cpp
        Inspectors/GroupFilterHelper.hpp
        Inspectors/GroupFilterHelper.cpp

        # Type-specific property inspectors
        AnalogTimeSeries/AnalogTimeSeriesInspector.hpp
        AnalogTimeSeries/AnalogTimeSeriesInspector.cpp
        AnalogTimeSeries/AnalogTimeSeriesInspector.ui

        DigitalEventSeries/DigitalEventSeriesInspector.hpp
        DigitalEventSeries/DigitalEventSeriesInspector.cpp
        DigitalEventSeries/DigitalEventSeriesInspector.ui

        DigitalIntervalSeries/DigitalIntervalSeriesInspector.hpp
        DigitalIntervalSeries/DigitalIntervalSeriesInspector.cpp
        DigitalIntervalSeries/DigitalIntervalSeriesInspector.ui

        ImageData/ImageInspector.hpp
        ImageData/ImageInspector.cpp

        LineData/LineInspector.hpp
        LineData/LineInspector.cpp
        LineData/LineInspector.ui

        MaskData/MaskInspector.hpp
        MaskData/MaskInspector.cpp
        MaskData/MaskInspector.ui

        PointData/PointInspector.hpp
        PointData/PointInspector.cpp
        PointData/PointInspector.ui

        TensorData/TensorInspector.hpp
        TensorData/TensorInspector.cpp
        TensorData/TensorDesigner.hpp
        TensorData/TensorDesigner.cpp
        TensorData/ColumnConfigDialog.hpp
        TensorData/ColumnConfigDialog.cpp

        TimeFrameData/TimeFrameInspector.hpp
        TimeFrameData/TimeFrameInspector.cpp
        )

add_library(DataInspector_Widget STATIC ${DATA_INSPECTOR_WIDGET_SOURCES})

set_target_properties(DataInspector_Widget PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

target_link_libraries(DataInspector_Widget PUBLIC 
    DataViews
    Qt6::Widgets 
    Qt6::Core 
    Qt6::Gui
)

target_link_libraries(DataInspector_Widget PUBLIC DataTypeEnum)
target_link_libraries(DataInspector_Widget PUBLIC EditorState)

target_link_libraries(DataInspector_Widget PRIVATE DataManager)
target_link_libraries(DataInspector_Widget PRIVATE TimeFrame)
target_link_libraries(DataInspector_Widget PRIVATE Entity)
target_link_libraries(DataInspector_Widget PRIVATE TensorData)
target_link_libraries(DataInspector_Widget PRIVATE EditorState)
target_link_libraries(DataInspector_Widget PRIVATE GroupManagementWidget)
target_link_libraries(DataInspector_Widget PRIVATE nlohmann_json::nlohmann_json)
target_link_libraries(DataInspector_Widget PRIVATE DataExport_Widget)
target_link_libraries(DataInspector_Widget PRIVATE DataManagerIO)
target_link_libraries(DataInspector_Widget PRIVATE MediaExport)
target_link_libraries(DataInspector_Widget PRIVATE Collapsible_Widget)
target_link_libraries(DataInspector_Widget PRIVATE TensorDesign)
target_link_libraries(DataInspector_Widget PRIVATE TransformsV2)
target_link_libraries(DataInspector_Widget PRIVATE TransformsV2_Widget)

# Command Listener Dependencies
target_link_libraries(DataInspector_Widget PRIVATE Commands)
target_link_libraries(DataInspector_Widget PRIVATE DataSynthesizer)
target_link_libraries(DataInspector_Widget PRIVATE DeepLearning)

target_include_directories(DataInspector_Widget PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>" # This directory
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>" # Parent for sibling widgets
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>" # For DataManager etc
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

set_target_compiler_warnings(DataInspector_Widget)

set_target_properties(DataInspector_Widget PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
) 
enable_whiskertoolbox_shared_qt_pch(DataInspector_Widget)
