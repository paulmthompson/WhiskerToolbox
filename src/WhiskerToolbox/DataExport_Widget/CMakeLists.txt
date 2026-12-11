
find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui)

set(DATAEXPORT_WIDGET_SOURCES
        GenericDataSaver_Widget.cpp
        GenericDataSaver_Widget.hpp
)


add_library(DataExport_Widget STATIC ${DATAEXPORT_WIDGET_SOURCES})

set_target_properties(DataExport_Widget PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

target_link_libraries(DataExport_Widget PRIVATE 
    Qt6::Widgets 
    Qt6::Core 
    Qt6::Gui
)

target_link_libraries(DataExport_Widget PRIVATE AutoParamWidget)
target_link_libraries(DataExport_Widget PRIVATE Commands)
target_link_libraries(DataExport_Widget PRIVATE DataManager)
target_link_libraries(DataExport_Widget PRIVATE WhiskerToolbox::StateManagement)
target_link_libraries(DataExport_Widget PRIVATE DataManagerIO)

target_include_directories(DataExport_Widget PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>" #This directory
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>" #This directory
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>" #For data manager 
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

set_target_compiler_warnings(DataExport_Widget)

# Enable automoc for Qt
set_target_properties(DataExport_Widget PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
) 
enable_whiskertoolbox_shared_qt_pch(DataExport_Widget)