if (APPLE)
    message(STATUS "CorePlotting tests currently not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "CorePlotting tests currently not supported on Windows")
    return()
endif()

add_executable(test_CoreUtilities
    ProbeGeometry.test.cpp
)

target_link_libraries(test_CoreUtilities PRIVATE
    Catch2::Catch2WithMain
    CoreUtilities
)

target_include_directories(test_CoreUtilities PRIVATE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/CoreUtilities/include>"
)

set_target_compiler_warnings(test_CoreUtilities)

catch_discover_tests(test_CoreUtilities)

enable_whiskertoolbox_shared_test_pch(test_CoreUtilities)
