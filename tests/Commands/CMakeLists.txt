if (APPLE)
    message(STATUS "Testing Currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing Currently not supported on Windows")
    return()
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

add_executable(test_commands

        ${CMAKE_SOURCE_DIR}/tests/shared/RegisterCommandsListener.cpp
        
        ${CMAKE_SOURCE_DIR}/src/Commands/GetEntityIdsInRange.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/Commands.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/AdvanceFrame.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/UpsampleTimeFrame.test.cpp

        ${CMAKE_SOURCE_DIR}/src/Commands/DataObjects/LeafMutationCommands.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/DataObjects/DigitalTimeSeries/SetEventAtTime.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/DataObjects/Lines/ClearLineDataAtTime.test.cpp

        ${CMAKE_SOURCE_DIR}/src/Commands/IO/SaveData.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/IO/SaveDataDigitalEvent.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/IO/SaveDataDigitalInterval.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/IO/SaveDataAnalog.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/IO/LoadData.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/IO/LoadConfigBuilder.test.cpp

        ${CMAKE_SOURCE_DIR}/src/Commands/Identity/IdentityCommands.test.cpp

        ${CMAKE_SOURCE_DIR}/src/Commands/Core/Validation.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/Core/CommandDispatcher.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/Core/CommandRecorder.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/Core/CommandFactory.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/Core/CommandRegistry.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/Core/CommandInfo.test.cpp
        ${CMAKE_SOURCE_DIR}/src/Commands/Core/VariableSubstitution.test.cpp
)

target_link_libraries(test_commands PRIVATE Catch2::Catch2WithMain DataManager Commands TransformsV2)
target_link_libraries(test_commands PRIVATE DeepLearning)

target_link_libraries(test_commands PRIVATE WhiskerToolbox::TimeController)
target_link_libraries(test_commands PRIVATE WhiskerToolbox::AnalogTimeSeries)
target_link_libraries(test_commands PRIVATE WhiskerToolbox::DigitalTimeSeries)
target_link_libraries(test_commands PRIVATE WhiskerToolbox::PointData)
target_link_libraries(test_commands PRIVATE WhiskerToolbox::LineData)
target_link_libraries(test_commands PRIVATE WhiskerToolbox::MaskData)
target_link_libraries(test_commands PRIVATE DataManagerIO)

# DataSynthesizer uses static registration — whole-archive required
if(APPLE)
    target_link_libraries(test_commands PRIVATE -Wl,-force_load,$<TARGET_FILE:DataSynthesizer>)
elseif(MSVC)
    target_link_options(test_commands PRIVATE /WHOLEARCHIVE:DataSynthesizer)
    target_link_libraries(test_commands PRIVATE DataSynthesizer)
else()
    target_link_libraries(test_commands PRIVATE -Wl,--whole-archive DataSynthesizer -Wl,--no-whole-archive)
endif()

target_include_directories(test_commands PRIVATE
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/Commands>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/..>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/tests/Commands>"
)

if (ENABLE_DETAILED_TEST_DISCOVERY)
    if (WIN32)
        catch_discover_tests(test_commands
                DL_PATHS
                "$ENV{PATH}"
                "${CMAKE_BINARY_DIR}"
        )
    else()
        catch_discover_tests(test_commands)
    endif()
else()
    add_test(NAME test_commands_all
        COMMAND test_commands
        )
endif()

enable_whiskertoolbox_shared_test_pch(test_commands)