if (APPLE)
    message(STATUS "Testing Currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing Currently not supported on Windows")
    return()
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui Test)
find_package(nlohmann_json CONFIG REQUIRED)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

add_executable(test_auto_param_widget
    AutoParamWidget.test.cpp
)

target_link_libraries(test_auto_param_widget PRIVATE
    Catch2::Catch2WithMain
    AutoParamWidget
    WhiskerToolbox::ParameterSchema
    Qt6::Widgets
    Qt6::Core
    Qt6::Test
)

target_include_directories(test_auto_param_widget PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
)

set_target_compiler_warnings(test_auto_param_widget)

if (ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_auto_param_widget
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME test_auto_param_widget_all
        COMMAND test_auto_param_widget
    )
    set_property(TEST test_auto_param_widget_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

enable_whiskertoolbox_shared_qt_test_pch(test_auto_param_widget)

add_executable(test_io_registry_autoparam_smoke
    IORegistryAutoParamSmoke.test.cpp
)

target_link_libraries(test_io_registry_autoparam_smoke PRIVATE
    Catch2::Catch2WithMain
    AutoParamWidget
    WhiskerToolbox::ParameterSchema
    DataManagerIO
    nlohmann_json::nlohmann_json
    Qt6::Widgets
    Qt6::Core
    Qt6::Test
)

if (ENABLE_SPIKE2_SONPY)
    target_link_libraries(test_io_registry_autoparam_smoke PRIVATE DataManagerIO_Spike2SonPy)
    target_compile_definitions(test_io_registry_autoparam_smoke PRIVATE ENABLE_SPIKE2_SONPY)
endif()

target_include_directories(test_io_registry_autoparam_smoke PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
)

set_target_compiler_warnings(test_io_registry_autoparam_smoke)

if (ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_io_registry_autoparam_smoke
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME test_io_registry_autoparam_smoke_all
        COMMAND test_io_registry_autoparam_smoke
    )
    set_property(TEST test_io_registry_autoparam_smoke_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

enable_whiskertoolbox_shared_qt_test_pch(test_io_registry_autoparam_smoke)
