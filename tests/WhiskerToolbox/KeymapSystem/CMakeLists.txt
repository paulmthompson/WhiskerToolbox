if (APPLE)
    message(STATUS "Testing Currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing Currently not supported on Windows")
    return()
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

add_executable(test_keymap_system
    ${CMAKE_SOURCE_DIR}/tests/shared/RegisterCommandsListener.cpp
    test_keymap_manager.cpp
)

set_target_properties(test_keymap_system PROPERTIES
    AUTOMOC ON
)

target_link_libraries(test_keymap_system PRIVATE
    Catch2::Catch2WithMain
    DataManager
    EditorState
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    WhiskerToolbox::KeymapSystem
)

# Command Listener Dependencies
target_link_libraries(test_keymap_system PRIVATE Commands)
target_link_libraries(test_keymap_system PRIVATE DataSynthesizer)
target_link_libraries(test_keymap_system PRIVATE TransformsV2)
target_link_libraries(test_keymap_system PRIVATE DeepLearning)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_keymap_system)
else()
    add_test(NAME test_keymap_system_all
        COMMAND test_keymap_system
    )
endif()

set_target_compiler_warnings(test_keymap_system)

enable_whiskertoolbox_shared_qt_test_pch(test_keymap_system)
