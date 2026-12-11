
#I need this before torch include to avoid protobuf
# target conflicts
find_package(nlohmann_json CONFIG REQUIRED)
find_package(reflectcpp CONFIG REQUIRED)
#if (ENABLE_UI AND ENABLE_ORTOOLS)
    find_package(OpenCV CONFIG)
#endif()

set(CMAKE_CUDA_FLAGS "-allow-unsupported-compiler")
find_package(Torch REQUIRED)

set(DEEP_LEARNING_SOURCES
    bindings/BindingParamSchemas.cpp
    bindings/BindingParamSchemas.hpp
    bindings/DeepLearningBindingData.hpp
    bindings/EncoderDecoderBindingTypes.hpp
    bindings/SlotBindingTypes.hpp
    torch_helpers.hpp
    register_deeplearning_commands.hpp
    register_deeplearning_commands.cpp

    models/efficientvit/efficientvit.hpp
    models/efficientvit/efficientvit.cpp

    models/EfficientSAM/EfficientSAM.hpp
    models/EfficientSAM/EfficientSAM.cpp

    models/scm/scm.hpp
    models/scm/scm.cpp

    channel_encoding/ChannelEncoder.hpp
    channel_encoding/EncoderParamSchemas.hpp
    channel_encoding/ImageEncoder.hpp
    channel_encoding/ImageEncoder.cpp
    channel_encoding/Point2DEncoder.hpp
    channel_encoding/Point2DEncoder.cpp
    channel_encoding/Mask2DEncoder.hpp
    channel_encoding/Mask2DEncoder.cpp
    channel_encoding/Line2DEncoder.hpp
    channel_encoding/Line2DEncoder.cpp
    channel_encoding/EncoderFactory.hpp
    channel_encoding/EncoderFactory.cpp
    channel_encoding/EncoderDispatch.hpp
    channel_encoding/EncoderDispatch.cpp

    spatial/SpatialResize.hpp
    spatial/SpatialResize.cpp

    channel_decoding/ChannelDecoder.hpp
    channel_decoding/DecoderParamSchemas.hpp
    channel_decoding/TensorToPoint2D.hpp
    channel_decoding/TensorToPoint2D.cpp
    channel_decoding/TensorToMask2D.hpp
    channel_decoding/TensorToMask2D.cpp
    channel_decoding/TensorToLine2D.hpp
    channel_decoding/TensorToLine2D.cpp
    channel_decoding/DecoderFactory.hpp
    channel_decoding/DecoderFactory.cpp
    channel_decoding/DecoderDispatch.hpp
    channel_decoding/DecoderDispatch.cpp

    constraints/ConstraintEnforcer.hpp
    constraints/ConstraintEnforcer.cpp

    device/DeviceManager.hpp
    device/DeviceManager.cpp

    models_v2/TensorSlotDescriptor.hpp
    models_v2/ModelInfo.hpp
    models_v2/ModelBase.hpp
    models_v2/ModelExecution.hpp
    models_v2/ModelExecution.cpp

    models_v2/backends/InferenceBackend.hpp
    models_v2/backends/TorchScriptBackend.hpp
    models_v2/backends/TorchScriptBackend.cpp
    models_v2/backends/AOTInductorBackend.hpp
    models_v2/backends/AOTInductorBackend.cpp

    registry/ModelRegistry.hpp
    registry/ModelRegistry.cpp
    registry/RegisterModelConfiguration.hpp

    runtime/RuntimeModelSpec.hpp
    runtime/RuntimeModelSpec.cpp
    runtime/RuntimeModel.hpp
    runtime/RuntimeModel.cpp

    models_v2/neurosam/NeuroSAMModel.hpp
    models_v2/neurosam/NeuroSAMModel.cpp
    models_v2/neurosam/NeuroSAMModelParams.hpp
    models_v2/neurosam/NeuroSAMParamSchemas.hpp
    models_v2/neurosam/NeuroSAMConfiguration.hpp
    models_v2/neurosam/NeuroSAMConfiguration.cpp

    models_v2/general_encoder/GeneralEncoderModel.hpp
    models_v2/general_encoder/GeneralEncoderModel.cpp
    models_v2/general_encoder/GeneralEncoderModelParams.hpp
    models_v2/general_encoder/GeneralEncoderParamSchemas.hpp
    models_v2/general_encoder/GeneralEncoderConfiguration.hpp
    models_v2/general_encoder/GeneralEncoderConfiguration.cpp

    channel_decoding/TensorToFeatureVector.hpp
    channel_decoding/TensorToFeatureVector.cpp

    post_encoder/PostEncoderModule.hpp
    post_encoder/PostEncoderModuleParams.hpp
    post_encoder/PostEncoderParamSchemas.hpp
    post_encoder/PostEncoderModuleRegistry.hpp
    post_encoder/PostEncoderModuleRegistry.cpp
    post_encoder/RegisterPostEncoderModule.hpp
    post_encoder/GlobalAvgPoolModule.hpp
    post_encoder/GlobalAvgPoolModule.cpp
    post_encoder/SpatialPointExtractModule.hpp
    post_encoder/SpatialPointExtractModule.cpp
    post_encoder/PostEncoderPipeline.hpp
    post_encoder/PostEncoderPipeline.cpp
    post_encoder/PostEncoderOutputTransform.hpp
    post_encoder/PostEncoderOutputTransform.cpp

    storage/DataBankEntry.hpp
    storage/DataBankEncode.hpp
    storage/DataBankEncode.cpp
    storage/DataBank.hpp
    storage/DataBank.cpp
)

add_library(DeepLearning STATIC ${DEEP_LEARNING_SOURCES})

target_include_directories(DeepLearning PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
    "$<INSTALL_INTERFACE:include>"
)

target_link_libraries(DeepLearning PRIVATE "${TORCH_LIBRARIES}")
if(ENABLE_NEURALYZER_CUDA)
    if(TARGET CUDA::cupti)
        target_link_libraries(DeepLearning PRIVATE CUDA::cupti)
    elseif(LINUX AND DEFINED TORCH_INSTALL_PREFIX)
        file(GLOB _torch_cupti_libs "${TORCH_INSTALL_PREFIX}/lib/libcupti*.so*")
        if(_torch_cupti_libs)
            target_link_libraries(DeepLearning PRIVATE ${_torch_cupti_libs})
        endif()
    endif()
endif()
target_link_libraries(DeepLearning PUBLIC NEURALYZER_GEOMETRY)
target_link_libraries(DeepLearning PUBLIC WhiskerToolbox::ParameterSchema)

if(ENABLE_EXECUTORCH)
    target_sources(DeepLearning PRIVATE
        models_v2/backends/ExecuTorchBackend.hpp
        models_v2/backends/ExecuTorchBackend.cpp
    )
    target_link_libraries(DeepLearning PRIVATE executorch)
    target_link_libraries(DeepLearning PRIVATE extension_module_static)
    target_link_libraries(DeepLearning PRIVATE extension_tensor)
    target_compile_definitions(DeepLearning PUBLIC DL_HAS_EXECUTORCH)
endif()

target_link_libraries(DeepLearning PUBLIC reflectcpp::reflectcpp)
target_link_libraries(DeepLearning PUBLIC spdlog::spdlog)
target_link_libraries(DeepLearning PRIVATE DataManager)
target_link_libraries(DeepLearning PRIVATE Commands)

set_target_compiler_warnings(DeepLearning)
target_compile_options(DeepLearning PRIVATE ${TORCH_CXX_FLAGS})

set_target_properties(DeepLearning PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_library(WhiskerToolbox::DeepLearning ALIAS DeepLearning)

enable_whiskertoolbox_pch(DeepLearning)
if(NOT DISABLE_PCH)
    target_precompile_headers(DeepLearning PRIVATE <ATen/core/Tensor.h> <ATen/Functions.h>)
endif()