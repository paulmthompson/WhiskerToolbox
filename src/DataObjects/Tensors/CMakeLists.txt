

find_package(nlohmann_json CONFIG REQUIRED)

# Armadillo is always required (for ArmadilloTensorStorage, which is always available)
find_package(Armadillo REQUIRED)

if(TENSOR_BACKEND_LIBTORCH)
    set(CMAKE_CUDA_FLAGS "-allow-unsupported-compiler")
    find_package(Torch REQUIRED)
endif()

# Set backend-specific variables
if(TENSOR_BACKEND_LIBTORCH)
    message(STATUS "TensorData: Using LibTorch backend")

    # Backend sources
    set(BACKEND_SOURCES
       # Tensor_Data_LibTorch.cpp
        storage/LibTorchTensorStorage.hpp
        storage/LibTorchTensorStorage.cpp
    )
    
    # Backend libraries (Armadillo always linked for ArmadilloTensorStorage)
    set(BACKEND_LIBRARIES "${TORCH_LIBRARIES}" armadillo ${ARMADILLO_LIBRARIES})
    
    # Backend definitions
    set(BACKEND_DEFINITIONS TENSOR_BACKEND_LIBTORCH)
    
else()
    message(STATUS "TensorData: Using Armadillo backend")

    # Backend sources
    set(BACKEND_SOURCES
    #    Tensor_Data_Armadillo.cpp
    )
    
    # Backend libraries (also link Armadillo for ArmadilloTensorStorage which is always available)
    set(BACKEND_LIBRARIES armadillo  ${ARMADILLO_LIBRARIES})

    # Backend definitions
    set(BACKEND_DEFINITIONS TENSOR_BACKEND_ARMADILLO)
    
endif()

# Common tensor sources
set(TENSOR_SOURCES
    #Tensor_Data.hpp
    TensorData.hpp
    TensorData.cpp
    DimensionDescriptor.hpp
    DimensionDescriptor.cpp
    RowDescriptor.hpp
    RowDescriptor.cpp
    InvalidationWiringFn.hpp
    storage/TensorStorageBase.hpp
    storage/ArmadilloTensorStorage.hpp
    storage/ArmadilloTensorStorage.cpp
    storage/DenseTensorStorage.hpp
    storage/DenseTensorStorage.cpp
    storage/LazyColumnTensorStorage.hpp
    storage/LazyColumnTensorStorage.cpp
    storage/TensorStorageWrapper.hpp
    storage/TensorStorageWrapper.cpp
    ${BACKEND_SOURCES}
)

add_library(TensorData STATIC ${TENSOR_SOURCES})

# Set up include directories
target_include_directories(TensorData PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>" # For TimeFrame includes
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>  # For DataManager includes
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>     # For local includes
    $<INSTALL_INTERFACE:include>
)

# Note: numpy loading has been moved to DataManagerNumpy (IO/formats/Numpy)

# Link required libraries
target_link_libraries(TensorData PUBLIC nlohmann_json::nlohmann_json)
target_link_libraries(TensorData PUBLIC WhiskerToolbox::ObserverData)
target_link_libraries(TensorData PUBLIC WhiskerToolbox::TimeFrame)
target_link_libraries(TensorData PUBLIC WhiskerToolbox::Entity)
target_link_libraries(TensorData PUBLIC DataTypeTraits)

# Armadillo is always PUBLIC (ArmadilloTensorStorage.hpp includes <armadillo>)
target_link_libraries(TensorData PUBLIC armadillo ${ARMADILLO_LIBRARIES})


# Set backend-specific compile definitions as PRIVATE
# Note: TENSOR_BACKEND_LIBTORCH is PRIVATE because torch headers conflict with
# Catch2's CHECK macro (c10/util/logging_is_not_google_glog.h defines CHECK).
# Consumers that want the LibTorch API must opt in by defining
# TENSOR_BACKEND_LIBTORCH themselves and linking torch.
# The TENSOR_BACKEND_LIBTORCH_AVAILABLE definition is exported PUBLIC for
# consumers to detect availability without including torch headers.
message(STATUS "Using Backend definition: ${BACKEND_DEFINITIONS}")
target_compile_definitions(TensorData PRIVATE ${BACKEND_DEFINITIONS})
if(TENSOR_BACKEND_LIBTORCH)
    target_compile_definitions(TensorData PUBLIC TENSOR_BACKEND_LIBTORCH_AVAILABLE)
endif()

set_target_compiler_warnings(TensorData)

if(TENSOR_BACKEND_LIBTORCH)
    
    target_compile_options(TensorData PRIVATE ${TORCH_CXX_FLAGS})

    if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_compile_options(TensorData PRIVATE -stdlib=libstdc++) #This should be appended
    endif()

    target_link_libraries(TensorData PRIVATE ${TORCH_LIBRARIES})
    if(ENABLE_NEURALYZER_CUDA)
        if(TARGET CUDA::cupti)
            target_link_libraries(TensorData PRIVATE CUDA::cupti)
        elseif(LINUX AND DEFINED TORCH_INSTALL_PREFIX)
            file(GLOB _torch_cupti_libs "${TORCH_INSTALL_PREFIX}/lib/libcupti*.so*")
            if(_torch_cupti_libs)
                target_link_libraries(TensorData PRIVATE ${_torch_cupti_libs})
            endif()
        endif()
    endif()
endif()

# Set output properties
set_target_properties(TensorData PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Create alias for consistent naming
add_library(WhiskerToolbox::TensorData ALIAS TensorData)
enable_whiskertoolbox_pch(TensorData)
