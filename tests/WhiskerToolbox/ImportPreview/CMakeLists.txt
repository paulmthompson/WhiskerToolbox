# Tests for ImportPreview

if (APPLE)
    message(STATUS "ImportPreview tests currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "ImportPreview tests currently not supported on Windows")
    return()
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui Test)

add_executable(ImportPreviewRegistry_test
    ImportPreviewRegistry.test.cpp
)

target_link_libraries(ImportPreviewRegistry_test
    PRIVATE
        Catch2::Catch2WithMain
        Qt6::Test
        Qt6::Widgets
        Qt6::Core
        WhiskerToolbox::ImportPreview_Core
        WhiskerToolbox::ImportPreview_Registration
)

if (ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(ImportPreviewRegistry_test
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME ImportPreviewRegistry_test_all
        COMMAND ImportPreviewRegistry_test
    )
    set_property(TEST ImportPreviewRegistry_test_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

set_target_compiler_warnings(ImportPreviewRegistry_test)
enable_whiskertoolbox_shared_test_pch(ImportPreviewRegistry_test)

# ── Isolated ImportPreview_CSV Unit Tests ───────────────────────────────────
add_executable(CsvImportPreview_test
    CsvImportPreview.test.cpp
)

target_link_libraries(CsvImportPreview_test
    PRIVATE
        Catch2::Catch2WithMain
        Qt6::Test
        Qt6::Widgets
        Qt6::Core
        Qt6::Gui
        WhiskerToolbox::ImportPreview_CSV
)

if (ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(CsvImportPreview_test
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME CsvImportPreview_test_all
        COMMAND CsvImportPreview_test
    )
    set_property(TEST CsvImportPreview_test_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

set_target_compiler_warnings(CsvImportPreview_test)
enable_whiskertoolbox_shared_test_pch(CsvImportPreview_test)
