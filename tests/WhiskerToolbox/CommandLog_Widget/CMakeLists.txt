if (APPLE)
    message(STATUS "Testing currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing currently not supported on Windows")
    return()
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Widgets)

add_executable(CommandLogWidget_test
    CommandLogWidget.test.cpp
)

set_target_properties(CommandLogWidget_test PROPERTIES
    AUTOMOC ON
)

target_link_libraries(CommandLogWidget_test PRIVATE
    Catch2::Catch2WithMain
    Qt6::Core
    Qt6::Widgets
    CommandLog_Widget
    Commands
    DataManager
    WhiskerToolbox::DigitalTimeSeries
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(CommandLogWidget_test
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME CommandLogWidget_test_all
        COMMAND CommandLogWidget_test
    )
    set_property(TEST CommandLogWidget_test_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

set_target_compiler_warnings(CommandLogWidget_test)

enable_whiskertoolbox_shared_qt_test_pch(CommandLogWidget_test)
