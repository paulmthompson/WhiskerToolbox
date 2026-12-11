if (APPLE)
    message(STATUS "Testing Currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing Currently not supported on Windows")
    return()
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui Test)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

add_executable(test_data_inspector_widget
    ${CMAKE_SOURCE_DIR}/tests/shared/RegisterCommandsListener.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget/DataInspectorPropertiesWidget.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget/AnalogTimeSeries/AnalogTimeSeriesInspector.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget/DigitalEventSeries/DigitalEventSeriesInspector.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesInspector.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget/LineData/LineInspector.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget/MaskData/MaskInspector.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget/PointData/PointInspector.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget/utils/InspectorTableSort.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget/TensorData/ColumnConfigDialog.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataInspector_Widget/DataInspectorTimeSync.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataInspector_Widget/GenericDataSaver_Widget.test.cpp
)

target_link_libraries(test_data_inspector_widget PRIVATE 
    Catch2::Catch2WithMain 
    AutoParamWidget
    DataExport_Widget
    DataInspector_Widget 
    DataManager 
    DataManagerIO
    GroupManagementWidget
    Entity
    Commands
    DataSynthesizer
    Qt6::Widgets
    Qt6::Core
    Qt6::Test
    TimeScrollBar
    TransformsV2_Widget
)

if(APPLE)
    target_link_libraries(test_data_inspector_widget PRIVATE -Wl,-force_load,$<TARGET_FILE:TransformsV2>)
elseif(MSVC)
    target_link_options(test_data_inspector_widget PRIVATE /WHOLEARCHIVE:TransformsV2)
    target_link_libraries(test_data_inspector_widget PRIVATE TransformsV2)
else()
    target_link_libraries(test_data_inspector_widget PRIVATE -Wl,--whole-archive TransformsV2 -Wl,--no-whole-archive)
endif()

target_include_directories(test_data_inspector_widget PRIVATE
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DataManager>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataInspector_Widget>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataInspector_Widget>"
)

# Enable Qt MOC for the test
set_target_properties(test_data_inspector_widget PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_data_inspector_widget
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME test_data_inspector_widget_all
        COMMAND test_data_inspector_widget
    )
    set_property(TEST test_data_inspector_widget_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

set_target_compiler_warnings(test_data_inspector_widget)

enable_whiskertoolbox_shared_qt_test_pch(test_data_inspector_widget)

# =============================================================================
# Standalone DataViews test — verifies DataViews builds and runs without
# DataInspector_Widget, TransformsV2, DeepLearning, or DataSynthesizer.
# =============================================================================
add_executable(DataViews_test
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataInspector_Widget/DataViews.test.cpp
)

target_link_libraries(DataViews_test PRIVATE
    Catch2::Catch2WithMain
    WhiskerToolbox::DataViews
    DataManager
    WhiskerToolbox::AnalogTimeSeries
    WhiskerToolbox::DigitalTimeSeries
    WhiskerToolbox::LineData
    WhiskerToolbox::MaskData
    WhiskerToolbox::MediaData
    WhiskerToolbox::PointData
    WhiskerToolbox::TensorData
    Qt6::Widgets
    Qt6::Core
    Qt6::Test
)

target_include_directories(DataViews_test PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DataManager>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox>"
)

set_target_properties(DataViews_test PROPERTIES
    AUTOMOC ON
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(DataViews_test
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME DataViews_test_all
        COMMAND DataViews_test
    )
    set_property(TEST DataViews_test_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

set_target_compiler_warnings(DataViews_test)
enable_whiskertoolbox_shared_qt_test_pch(DataViews_test)