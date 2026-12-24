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

add_executable(test_data_viewer_widget
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataViewer_Widget/Core/DataViewerStateData.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataViewer_Widget/Core/TimeSeriesDataStore.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataViewer_Widget/Rendering/AnalogVertexCache.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataViewer_Widget/Rendering/OpenGLWidget.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataViewer_Widget/UI/DataViewer_Widget.test.cpp

    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataViewer_Widget/SeriesOptionsRegistry.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataViewer_Widget/OrderingPolicyResolver.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataViewer_Widget/SwindaleSpikeSorterLoader.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataViewer_Widget/AnalogVertexCachePlayback.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataViewer_Widget/DataViewerState.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/DataViewer_Widget/DataViewerState.integration.test.cpp

    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/whiskertoolbox.qrc
)

target_link_libraries(test_data_viewer_widget PRIVATE 
    Catch2::Catch2WithMain 
    DataViewer_Widget 
    DataViewer
    DataManager 
    Commands
    PlottingOpenGL  # Contains ShaderManager
    Qt6::Widgets
    Qt6::Core
    Qt6::Test
)

target_link_libraries(test_data_viewer_widget PRIVATE WhiskerToolbox::AnalogTimeSeries)
target_link_libraries(test_data_viewer_widget PRIVATE WhiskerToolbox::DigitalTimeSeries)


target_include_directories(test_data_viewer_widget PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataViewer_Widget>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataManager>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/PlottingOpenGL>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/CoreGeometry>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DataManager>"
)

# Enable Qt MOC for the test
set_target_properties(test_data_viewer_widget PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_data_viewer_widget)
    set_catch_discovered_tests_properties(test_data_viewer_widget PROPERTIES
        ENVIRONMENT "ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0;QT_QPA_PLATFORM=xcb;LIBGL_ALWAYS_INDIRECT=0"
    )

else()

    add_test(NAME test_data_viewer_widget_all
        COMMAND test_data_viewer_widget
        )
    set_property(TEST test_data_viewer_widget_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0;QT_QPA_PLATFORM=xcb;LIBGL_ALWAYS_INDIRECT=0")
endif()

set_target_compiler_warnings(test_data_viewer_widget)

enable_whiskertoolbox_shared_qt_test_pch(test_data_viewer_widget)