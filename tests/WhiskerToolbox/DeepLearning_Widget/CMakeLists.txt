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

add_executable(test_dl_widgets
    QtTestApp.cpp
    DataSourceComboHelper.test.cpp
    DynamicInputSlotWidget.test.cpp
    OutputSlotWidget.test.cpp
    PostEncoderWidget.test.cpp
    DeepLearningState.test.cpp
    EncoderShapeWidget.test.cpp
    MemorySlotWidget.test.cpp
    ResultProcessor.test.cpp
)

target_link_libraries(test_dl_widgets PRIVATE
    Catch2::Catch2WithMain
    DeepLearning_Widget
    DataManager
    WhiskerToolbox::PointData
    WhiskerToolbox::LineData
    WhiskerToolbox::MaskData
    WhiskerToolbox::MediaData
    Qt6::Widgets
    Qt6::Core
    Qt6::Test
)

if (UNIX AND NOT APPLE)
    target_link_libraries(test_dl_widgets PRIVATE
        -Wl,--whole-archive DeepLearning -Wl,--no-whole-archive)
endif()

target_include_directories(test_dl_widgets PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DataManager>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DeepLearning>"
)

set_target_compiler_warnings(test_dl_widgets)

if (ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_dl_widgets
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0"
    )
else()
    add_test(NAME test_dl_widgets_all
        COMMAND test_dl_widgets
    )
    set_property(TEST test_dl_widgets_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0")
endif()

enable_whiskertoolbox_shared_qt_test_pch(test_dl_widgets)

# ─── Non-Qt SlotAssembler + LibTorch Integration Tests ──────────────────────
# Kept in a separate translation unit/target without Qt headers so Qt's `slots`
# macro never conflicts with libtorch headers.
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Torch REQUIRED)

add_executable(test_slot_assembler
    SlotAssembler.test.cpp
)

target_link_libraries(test_slot_assembler PRIVATE
    Catch2::Catch2WithMain
    DeepLearning_Widget
    DataManager
    WhiskerToolbox::PointData
    WhiskerToolbox::LineData
    WhiskerToolbox::MaskData
    WhiskerToolbox::MediaData
    "${TORCH_LIBRARIES}"
    nlohmann_json::nlohmann_json
)

if(ENABLE_NEURALYZER_CUDA)
    if(TARGET CUDA::cupti)
        target_link_libraries(test_slot_assembler PRIVATE CUDA::cupti)
    elseif(LINUX AND DEFINED TORCH_INSTALL_PREFIX)
        file(GLOB _torch_cupti_libs "${TORCH_INSTALL_PREFIX}/lib/libcupti*.so*")
        if(_torch_cupti_libs)
            target_link_libraries(test_slot_assembler PRIVATE ${_torch_cupti_libs})
        endif()
    endif()
endif()

if (UNIX AND NOT APPLE)
    target_link_libraries(test_slot_assembler PRIVATE
        -Wl,--whole-archive DeepLearning -Wl,--no-whole-archive)
endif()

target_include_directories(test_slot_assembler PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DataManager>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DeepLearning>"
    ${TORCH_INCLUDE_DIRS}
)

target_compile_definitions(test_slot_assembler PRIVATE
    TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

set_target_compiler_warnings(test_slot_assembler)

if (ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_slot_assembler
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0"
    )
else()
    add_test(NAME test_slot_assembler_all
        COMMAND test_slot_assembler
    )
    set_property(TEST test_slot_assembler_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0")
endif()

# Use per-target STL-only PCH inside tests/ so SlotAssembler.test.cpp matches
# WHISKERTOOLBOX_TEST_CXX_FLAGS while keeping <torch/script.h> + `#undef CHECK`
# isolated from Catch2 and Qt's `slots` macro.
enable_whiskertoolbox_pch(test_slot_assembler)
