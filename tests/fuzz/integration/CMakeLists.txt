# Integration fuzz tests for complex workflows

# Workspace/EditorRegistry serialization fuzz tests (Phase 3)
add_subdirectory(workspace)

# Transform Pipeline fuzz test
add_executable(fuzz_transform_pipeline
    fuzz_transform_pipeline.cpp
)

add_fuzz_test_with_instantiations(fuzz_transform_pipeline)

target_link_libraries(fuzz_transform_pipeline
    PRIVATE
        DataManager
        gtest
        gmock
        fuzztest::fuzztest
        fuzztest::fuzztest_gtest_main
)

# Add AddressSanitizer for better bug detection
# Note: Do NOT use -fsanitize=fuzzer here - FuzzTest uses GoogleTest mode
target_compile_options(fuzz_transform_pipeline
    PRIVATE
        -fsanitize=address
)

target_link_options(fuzz_transform_pipeline
    PRIVATE
        -fsanitize=address
)

# Register with gtest discovery
add_fuzz_test(fuzz_transform_pipeline)

# TensorDesign registry composition fuzz test
add_subdirectory(TensorDesign)

# TransformsV2 coverage-guided pipeline execution fuzz test
add_subdirectory(TransformsV2)
