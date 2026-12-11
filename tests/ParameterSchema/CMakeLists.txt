if (APPLE)
    message(STATUS "ParameterSchema tests currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "ParameterSchema tests currently not supported on Windows")
    return()
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

add_executable(test_parameter_schema_core
    test_field_types.test.cpp
)

target_link_libraries(test_parameter_schema_core PRIVATE
    Catch2::Catch2WithMain
    WhiskerToolbox::ParameterSchema
)

set_target_compiler_warnings(test_parameter_schema_core)

if (ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_parameter_schema_core
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME test_parameter_schema_core_all
        COMMAND test_parameter_schema_core
    )
    set_property(TEST test_parameter_schema_core_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

enable_whiskertoolbox_shared_test_pch(test_parameter_schema_core)
