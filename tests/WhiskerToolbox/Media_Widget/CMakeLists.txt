if (APPLE)
    message(STATUS "Testing Currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing Currently not supported on Windows")
    return()
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui Test)

# Include subdirectories for integration tests
add_subdirectory(UI)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

add_executable(test_media_widget
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/Media_Widget/Core/MediaWidgetState.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/Media_Widget/Core/MediaWidgetStateData.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/Media_Widget/UI/Media_Widget.test.cpp
    ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/Media_Widget/UI/MediaPropertiesWidget.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/MediaRulerViewport.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/MediaToolStrip_Widget.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/SelectToolOptions_Widget.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/PenToolOptions_Widget.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/EraserToolOptions_Widget.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/SmoothToolOptions_Widget.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/MediaSelectionHit.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/LineDrawOperations.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/LineEditOperations.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/Media_KeymapActions.test.cpp
    ${CMAKE_SOURCE_DIR}/tests/WhiskerToolbox/Media_Widget/Media_Window.test.cpp
)

target_link_libraries(test_media_widget PRIVATE 
    Catch2::Catch2WithMain 
    Media_Widget 
    DataManager 
    Qt6::Widgets
    Qt6::Core
    Qt6::Test
    WhiskerToolbox::LineData
    WhiskerToolbox::MaskData
    WhiskerToolbox::PointData
)

target_include_directories(test_media_widget PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/Media_Widget>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/CoreGeometry>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DataManager>"
)

# Enable Qt MOC for the test
set_target_properties(test_media_widget PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_media_widget PROPERTIES 
        ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME test_media_widget_all
        COMMAND test_media_widget
        )
    set_property(TEST test_media_widget_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

set_target_compiler_warnings(test_media_widget)

enable_whiskertoolbox_shared_qt_test_pch(test_media_widget)