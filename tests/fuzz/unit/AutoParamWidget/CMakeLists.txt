# AutoParamWidget JSON serialization fuzz tests
# Tests valid JSON emission, typed round-trip idempotence, and crash resistance
# across all widget field types using a single synthetic kitchen-sink schema.

find_package(Qt6 REQUIRED COMPONENTS Core Widgets Gui Test)
find_package(reflectcpp CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

add_executable(fuzz_auto_param_widget
    fuzz_auto_param_widget_json.cpp
)

add_fuzz_test_with_instantiations(fuzz_auto_param_widget)

set_target_properties(fuzz_auto_param_widget PROPERTIES
    AUTOMOC ON
)

target_include_directories(fuzz_auto_param_widget
    PRIVATE
        ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox
        ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(fuzz_auto_param_widget
    PRIVATE
        gtest
        fuzztest::fuzztest
        fuzztest::fuzztest_gtest_main
        reflectcpp::reflectcpp
        nlohmann_json::nlohmann_json
        Qt6::Core
        Qt6::Widgets
        Qt6::Gui
        Qt6::Test
        AutoParamWidget
        WhiskerToolbox::ParameterSchema
)

target_compile_options(fuzz_auto_param_widget
    PRIVATE
        -fsanitize=address
)

target_link_options(fuzz_auto_param_widget
    PRIVATE
        -fsanitize=address
)

# Suppress LeakSanitizer (yyjson leaks) and use offscreen Qt platform
add_fuzz_test(fuzz_auto_param_widget
    PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;QT_QPA_PLATFORM=offscreen"
)
