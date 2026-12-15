# Unified JSON pipeline resolver fuzz test

add_executable(fuzz_json_pipeline_resolver
    fuzz_json_pipeline_resolver.cpp
)

add_fuzz_test_with_instantiations(fuzz_json_pipeline_resolver)

target_link_libraries(fuzz_json_pipeline_resolver
    PRIVATE
        DataManager
        Commands
        gtest
        gmock
        fuzztest::fuzztest
        fuzztest::fuzztest_gtest_main
)

# Add AddressSanitizer for better bug detection
# Note: Do NOT use -fsanitize=fuzzer here - FuzzTest uses GoogleTest mode
target_compile_options(fuzz_json_pipeline_resolver
    PRIVATE
        -fsanitize=address
)

target_link_options(fuzz_json_pipeline_resolver
    PRIVATE
        -fsanitize=address
)

add_fuzz_test(fuzz_json_pipeline_resolver)
