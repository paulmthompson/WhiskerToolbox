# Tests for DataImport_Widget

if (APPLE)
    message(STATUS "DataImport_Widget tests currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "DataImport_Widget tests currently not supported on Windows")
    return()
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui Test)
find_package(reflectcpp CONFIG REQUIRED)

# === DataImportWidgetState Unit Tests ===
# These tests need the full DataImport_Widget library which includes DataManager dependency
add_executable(DataImportWidgetState_test
    DataImportWidgetState.test.cpp
)

target_link_libraries(DataImportWidgetState_test
    PRIVATE
        Catch2::Catch2WithMain
        Qt6::Test
        Qt6::Widgets
        Qt6::Core
        DataImport_Widget
        DataManager       # Required by DataImport_Widget
        DataManagerIO     # Required for loader registry
        TensorData        # Required for Tensor imports
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(DataImportWidgetState_test)
else()
    add_test(NAME DataImportWidgetState_test_all
        COMMAND DataImportWidgetState_test
        )
endif()

set_target_compiler_warnings(DataImportWidgetState_test)

enable_whiskertoolbox_shared_test_pch(DataImportWidgetState_test)

# === DataImportTypeRegistry Unit Tests ===
# These tests need the full registry with registered widget types
add_executable(DataImportTypeRegistry_test
    DataImportTypeRegistry.test.cpp
)

target_link_libraries(DataImportTypeRegistry_test
    PRIVATE
        Catch2::Catch2WithMain
        Qt6::Test
        Qt6::Widgets
        Qt6::Core
        DataImport_Widget
        DataManager       # Needed by widget factories
        DataManagerIO     # Required for loader registry
        TensorData        # Required for Tensor imports
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(DataImportTypeRegistry_test)
else()
    add_test(NAME DataImportTypeRegistry_test_all
        COMMAND DataImportTypeRegistry_test
        )
endif()

set_target_compiler_warnings(DataImportTypeRegistry_test)

enable_whiskertoolbox_shared_test_pch(DataImportTypeRegistry_test)

# === GenericDataImport_Widget Unit & Integration Tests ===
add_executable(GenericDataImport_Widget_test
    GenericDataImport_Widget.test.cpp
)

target_link_libraries(GenericDataImport_Widget_test
    PRIVATE
        Catch2::Catch2WithMain
        Qt6::Test
        Qt6::Widgets
        Qt6::Core
        AutoParamWidget
        Commands
        DataImport_Widget
        DataManager
        DataManagerIO
        LayoutTesting
        Scaling_Widget
        WhiskerToolbox::DataViews
        WhiskerToolbox::ImportPreview_Core
        WhiskerToolbox::PointData
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(GenericDataImport_Widget_test
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME GenericDataImport_Widget_test_all
        COMMAND GenericDataImport_Widget_test
    )
    set_property(TEST GenericDataImport_Widget_test_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

set_target_compiler_warnings(GenericDataImport_Widget_test)

enable_whiskertoolbox_shared_test_pch(GenericDataImport_Widget_test)

# === End-to-End IO Record, Portable JSON Export & Replay Integration Test ===
add_executable(EndToEndIORecordReplay_test
    EndToEndIORecordReplay.test.cpp
)

target_link_libraries(EndToEndIORecordReplay_test
    PRIVATE
        Catch2::Catch2WithMain
        Qt6::Test
        Qt6::Widgets
        Qt6::Core
        AutoParamWidget
        Commands
        DataExport_Widget
        DataImport_Widget
        DataManager
        DataManagerIO
        Scaling_Widget
        WhiskerToolbox::AnalogTimeSeries
        WhiskerToolbox::PointData
        WhiskerToolbox::TensorData
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(EndToEndIORecordReplay_test
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME EndToEndIORecordReplay_test_all
        COMMAND EndToEndIORecordReplay_test
    )
    set_property(TEST EndToEndIORecordReplay_test_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

set_target_compiler_warnings(EndToEndIORecordReplay_test)

enable_whiskertoolbox_shared_test_pch(EndToEndIORecordReplay_test)

# === ExportLoadConfigDialog End-to-End & Layout Tests ===
add_executable(ExportLoadConfigDialog_test
    ExportLoadConfigDialog.test.cpp
)

target_link_libraries(ExportLoadConfigDialog_test
    PRIVATE
        Catch2::Catch2WithMain
        Qt6::Test
        Qt6::Widgets
        Qt6::Core
        AutoParamWidget
        Commands
        DataExport_Widget
        DataImport_Widget
        DataManager
        DataManagerIO
        LayoutTesting
        Scaling_Widget
        WhiskerToolbox::AnalogTimeSeries
        WhiskerToolbox::PointData
        WhiskerToolbox::TensorData
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(ExportLoadConfigDialog_test
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME ExportLoadConfigDialog_test_all
        COMMAND ExportLoadConfigDialog_test
    )
    set_property(TEST ExportLoadConfigDialog_test_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

set_target_compiler_warnings(ExportLoadConfigDialog_test)

enable_whiskertoolbox_shared_test_pch(ExportLoadConfigDialog_test)