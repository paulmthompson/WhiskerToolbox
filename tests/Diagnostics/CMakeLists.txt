if (APPLE)
    message(STATUS "Diagnostics tests currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Diagnostics tests currently not supported on Windows")
    return()
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

add_executable(test_diagnostics
    ParameterPerturbation.test.cpp
    PropagatedUncertainty.test.cpp
    DeltaIntervalPropagator.test.cpp
    MonteCarloPropagator.test.cpp
    PropagateUncertaintyCommand.test.cpp
)

target_link_libraries(test_diagnostics PRIVATE
    Catch2::Catch2WithMain
    WhiskerToolbox::Diagnostics
    WhiskerToolbox::ParameterSchema
    WhiskerToolbox::TensorData
    WhiskerToolbox::Entity
    WhiskerToolbox::TimeFrame
    WhiskerToolbox::AnalogTimeSeries
    WhiskerToolbox::PointData
    WhiskerToolbox::TensorDesign
    DataManager
    Commands
)

# Force whole-archive linking for TransformsV2 so static RAII transform registrations are retained
if(APPLE)
    target_link_libraries(test_diagnostics PRIVATE -Wl,-force_load,$<TARGET_FILE:TransformsV2>)
elseif(MSVC)
    target_link_options(test_diagnostics PRIVATE /WHOLEARCHIVE:TransformsV2)
    target_link_libraries(test_diagnostics PRIVATE TransformsV2)
else()
    target_link_libraries(test_diagnostics PRIVATE -Wl,--whole-archive TransformsV2 -Wl,--no-whole-archive)
endif()

set_target_compiler_warnings(test_diagnostics)

if (ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_diagnostics
        PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    )
else()
    add_test(NAME test_diagnostics_all
        COMMAND test_diagnostics
    )
    set_property(TEST test_diagnostics_all PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

enable_whiskertoolbox_shared_test_pch(test_diagnostics)
