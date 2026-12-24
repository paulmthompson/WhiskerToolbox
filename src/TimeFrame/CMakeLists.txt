# TimeFrame Static Library
# This library provides time handling and strong time types implementation

add_library(TimeFrame STATIC
    TimeFrame.hpp
    TimeFrame.cpp
    TimeFrameIndex.hpp
    StrongTimeTypes.hpp
    TimeIndexStorage.hpp
    TimeIndexStorage.cpp
    TemporalGapSegmentation.hpp
    TemporalGapSegmentation.cpp
    interval_data.hpp
    ClockTicks.hpp
)

# Set up include directories
target_include_directories(TimeFrame PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

set_target_compiler_warnings(TimeFrame)

# Set target properties to match the main project
set_target_properties(TimeFrame PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Add alias for consistent naming
add_library(WhiskerToolbox::TimeFrame ALIAS TimeFrame)

enable_whiskertoolbox_shared_pch(TimeFrame)
