find_package(nlohmann_json CONFIG REQUIRED)

if(ENABLE_HDF5)
    find_package(HDF5 COMPONENTS CXX REQUIRED)
endif()

# Create MediaData as a separate shared library including all IO formats
set(MEDIADATA_SOURCES
    Media_Data.hpp
    Media_Data.cpp
    MediaDataFactory.hpp
    MediaDataFactory.cpp
    ImageProcessor.hpp
    ImageProcessor.cpp
    storage/MediaStorageBase.hpp
    storage/EmptyMediaStorage.hpp
    storage/InMemoryMediaStorage.hpp
    storage/InMemoryMediaStorage.cpp
    storage/MediaStorageWrapper.hpp
    storage/MediaStorageWrapper.cpp
)

# Add OpenCV-specific sources conditionally
if(ENABLE_OPENCV)
    list(APPEND MEDIADATA_SOURCES
        Image_Data.hpp
        Image_Data.cpp
        ImageDataRegistration.cpp
        IO/Image_Data_Loader.hpp
        IO/Image_Data_Loader.cpp
        IO/JSON/Image_Data_JSON.hpp
        IO/JSON/Image_Data_JSON.cpp
        OpenCVImageProcessor.hpp
        OpenCVImageProcessor.cpp
        storage/ImageSequenceMediaStorage.hpp
        storage/ImageSequenceMediaStorage.cpp
    )
endif()

# Add HDF5-specific sources conditionally
if(ENABLE_HDF5)
    list(APPEND MEDIADATA_SOURCES
        HDF5_Data.hpp
        HDF5_Data.cpp
        HDF5DataRegistration.cpp
        storage/HDF5MediaStorage.hpp
        storage/HDF5MediaStorage.cpp
    )
endif()

if(ENABLE_FFMPEG)
    list(APPEND MEDIADATA_SOURCES
        Video_Data.hpp
        Video_Data.cpp
        Video_Data_Loader.hpp
        VideoDataRegistration.cpp
        storage/VideoMediaStorage.hpp
        storage/VideoMediaStorage.cpp
    )
endif()

add_library(MediaData STATIC ${MEDIADATA_SOURCES})

# Set up include directories
target_include_directories(MediaData PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>  # For DataManager/utils and other utils
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>     # For IO subdirectories
    $<INSTALL_INTERFACE:include>
)

# Link to required libraries
target_link_libraries(MediaData PUBLIC
    NEURALYZER_GEOMETRY      # CoreGeometry
    WhiskerToolbox::ObserverData  # Observer
    TimeFrame                # TimeFrame  
    Entity                   # Entity
    nlohmann_json::nlohmann_json  # For JSON support
    DataTypeEnum                 # DataTypeEnum
)

target_link_libraries(MediaData PRIVATE CoreUtilities)

# Link OpenCV libraries conditionally
if(ENABLE_OPENCV)
    target_link_libraries(MediaData PRIVATE
       ImageProcessing
    )
    target_compile_definitions(MediaData PUBLIC ENABLE_OPENCV)
endif()

# Link HDF5 libraries conditionally
if(ENABLE_HDF5)
    if (APPLE)
        target_link_libraries(MediaData PRIVATE hdf5::hdf5-static hdf5::hdf5_cpp-static)
    else()
        target_link_libraries(MediaData PRIVATE hdf5::hdf5-shared hdf5::hdf5_cpp-shared)
    endif()
    # Add HDF5 compile definition for conditional compilation
    target_compile_definitions(MediaData PRIVATE ENABLE_HDF5)
endif()

if(ENABLE_FFMPEG)
    target_link_libraries(MediaData PRIVATE ffmpeg_wrapper::ffmpeg_wrapper)
    # Add FFMPEG compile definition for conditional compilation
    target_compile_definitions(MediaData PRIVATE ENABLE_FFMPEG)
endif()

set_target_compiler_warnings(MediaData)

# Set properties
set_target_properties(MediaData PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Create alias for consistent naming
add_library(WhiskerToolbox::MediaData ALIAS MediaData)

# Test sources
set(MEDIADATA_TEST_SOURCES
    # Add test sources here if they exist
)

# Add to global test list (following the pattern from Lines/CMakeLists.txt)
#get_property(test_sources GLOBAL PROPERTY DATAMANAGER_TEST_SOURCES)
#set_property(GLOBAL PROPERTY DATAMANAGER_TEST_SOURCES "${test_sources};${MEDIADATA_TEST_SOURCES}")
enable_whiskertoolbox_pch(MediaData)