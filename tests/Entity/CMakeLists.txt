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

add_executable(test_entity
    test_entity_registry.cpp
    test_entity_types.cpp
    test_time_entity.cpp

    ${CMAKE_SOURCE_DIR}/src/Entity/EntityGroupManager.test.cpp

    ${CMAKE_SOURCE_DIR}/src/Entity/Lineage/LineageRegistry.test.cpp
    ${CMAKE_SOURCE_DIR}/src/Entity/Lineage/LineageResolver.test.cpp
)

target_link_libraries(test_entity PRIVATE 
    Catch2::Catch2WithMain 
    WhiskerToolbox::Entity
    WhiskerToolbox::TimeFrame
)

target_include_directories(test_entity PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataManager>"
)

if (APPLE)
    set_target_properties(test_entity PROPERTIES
        BUILD_RPATH "${CMAKE_BINARY_DIR};${CMAKE_BINARY_DIR}/_deps/catch2-build/src"
        INSTALL_RPATH "@executable_path/../Frameworks"
    )
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()

if (WIN32)
    catch_discover_tests(test_entity
        DL_PATHS
        "$ENV{PATH}"
        "${CMAKE_BINARY_DIR}"
    )
else()
    catch_discover_tests(test_entity)
endif()

set_target_compiler_warnings(test_entity)

enable_whiskertoolbox_shared_test_pch(test_entity)

# Model-based state-machine property test (ShadowOracle v1 + ShadowOracle v2 + EntityInvariantChecker)
add_executable(test_entity_state_machine
    test_entity_lineage_state_machine.cpp
    oracle_v2/IdentitySnapshot.cpp
    oracle_v2/IdentitySnapshot.test.cpp
    oracle_v2/IdentityContractVerifier.cpp
    oracle_v2/IdentityContractVerifier.test.cpp
)

target_link_libraries(test_entity_state_machine PRIVATE
    Catch2::Catch2WithMain
    DataManager
    WhiskerToolbox::Entity
    WhiskerToolbox::TimeFrame
    WhiskerToolbox::PointData
    WhiskerToolbox::LineData
    WhiskerToolbox::MaskData
    WhiskerToolbox::DigitalTimeSeries
    WhiskerToolbox::AnalogTimeSeries
    WhiskerToolbox::TensorData
    NEURALYZER_GEOMETRY
)

target_include_directories(test_entity_state_machine PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/DataManager>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
)

catch_discover_tests(test_entity_state_machine)

set_target_compiler_warnings(test_entity_state_machine)
enable_whiskertoolbox_shared_test_pch(test_entity_state_machine)