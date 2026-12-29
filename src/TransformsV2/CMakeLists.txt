find_package(reflectcpp CONFIG REQUIRED)

#if (ENABLE_UI AND ENABLE_ORTOOLS)
    find_package(OpenCV CONFIG)
#endif()


set(TRANSFORM_V2_SOURCES

    PipelineValueStore/PipelineValueStore.hpp
    PipelineValueStore/PipelineValueStore.cpp

    detail/PipelineStep.hpp
    detail/PipelineStep.cpp
    detail/SegmentedExecution.hpp

        core/DataManagerIntegration.hpp
        core/DataManagerIntegration.cpp
        core/ElementRegistry.cpp
        core/ElementRegistry.hpp
        core/ElementRegistryRegistration.hpp
        core/ParamsValidation.hpp
        core/PipelineError.hpp
        core/RangeReductionRegistry.hpp
        core/RangeReductionRegistryRegistration.hpp
        core/registration/ImputeShortGapsCoupling.hpp
        core/registration/RegisterAnalogTransforms.cpp
        core/registration/RegisterDigitalTransforms.cpp
        core/registration/RegisterLineTransforms.cpp
        core/registration/RegisterMaskTransforms.cpp
        core/registration/RegisterPointTransforms.cpp
        core/registration/RegisterTemporalElementTransforms.cpp
        core/registration/RegisterTensorTransforms.cpp
        core/SegmentGapPolicy.hpp
        core/SegmentGapPolicy.cpp
        core/TensorColumnBuilders.hpp
        core/TensorColumnBuilders.cpp
        core/TensorColumnInvalidation.hpp
        core/TensorColumnInvalidation.cpp
        core/TransformCouplingCatalog.hpp
        core/TransformCouplingCatalog.cpp
        core/TransformTypes.hpp

        core/TransformPipeline.hpp
        core/TransformPipeline.cpp
        core/TypeChainResolver.hpp
        core/TypeChainResolver.cpp

        extension/gatherResult/GatherPipelineExecutor.hpp
        extension/gatherResult/GatherPipelineExecutor.cpp
        extension/gatherResult/RowGatherGeometry.hpp
        extension/gatherResult/RowGatherGeometry.cpp
        extension/gatherResult/GatherResultRowContext.hpp
        extension/ElementTransform.hpp
        extension/ParameterBinding.hpp
        extension/ParameterBindingRegistration.hpp
        extension/ParameterBinding.cpp
        extension/RangeReductionTypes.hpp

        io/ParameterIO.hpp
        io/ParameterIO.cpp
        io/PipelineDescriptor.hpp
        io/PipelineLibrary.hpp
        io/PipelineLibrary.cpp
        io/PipelineLoader.hpp
        io/PipelineLoader.cpp
        
        algorithms/AnalogEventThreshold/AnalogEventThreshold.hpp
        algorithms/AnalogEventThreshold/AnalogEventThreshold.cpp
        algorithms/AnalogIntervalThreshold/AnalogIntervalThreshold.hpp
        algorithms/AnalogIntervalThreshold/AnalogIntervalThreshold.cpp
        algorithms/AnalogIntervalPeak/AnalogIntervalPeak.hpp
        algorithms/AnalogIntervalPeak/AnalogIntervalPeak.cpp
        algorithms/LineMinPointDist/LineMinPointDist.hpp
        algorithms/LineMinPointDist/LineMinPointDist.cpp
        algorithms/MaskArea/MaskArea.hpp
        algorithms/MaskArea/MaskArea.cpp
        algorithms/SumReduction/SumReduction.hpp
        algorithms/SumReduction/SumReduction.cpp
        algorithms/AnalogHilbertPhase/AnalogHilbertPhase.hpp
        algorithms/AnalogHilbertPhase/AnalogHilbertPhase.cpp
        algorithms/DigitalIntervalBoolean/DigitalIntervalBoolean.hpp
        algorithms/DigitalIntervalBoolean/DigitalIntervalBoolean.cpp
        algorithms/EntityTimestamp/EntityTimestamp.hpp
        algorithms/EntityTimestamp/EntityTimestamp.cpp
        algorithms/EventToInterval/EventToInterval.hpp
        algorithms/EventToInterval/EventToInterval.cpp
        algorithms/FilterInInterval/FilterInInterval.hpp
        algorithms/FilterInInterval/FilterInInterval.cpp
        algorithms/IntervalToEvent/IntervalToEvent.hpp
        algorithms/IntervalToEvent/IntervalToEvent.cpp
        algorithms/PointCoordinate/PointCoordinate.hpp
        algorithms/PointCoordinate/PointCoordinate.cpp
        algorithms/PointCoordinateReduction/PointCoordinateReduction.hpp
        algorithms/PointCoordinateReduction/PointCoordinateReduction.cpp
        algorithms/PruneOverlappingIntervals/PruneOverlappingIntervals.hpp
        algorithms/PruneOverlappingIntervals/PruneOverlappingIntervals.cpp
        algorithms/IntervalReduction/IntervalReduction.hpp
        algorithms/IntervalReduction/IntervalReduction.cpp
        algorithms/IntervalMetric/IntervalMetric.hpp
        algorithms/IntervalMetric/IntervalMetric.cpp
        algorithms/IntervalToTick/IntervalToTick.hpp
        algorithms/IntervalToTick/IntervalToTick.cpp
        algorithms/TickToInterval/TickToInterval.hpp
        algorithms/TickToInterval/TickToInterval.cpp
        algorithms/LineAngle/LineAngle.hpp
        algorithms/LineAngle/LineAngle.cpp
        algorithms/LineBaseFlip/LineBaseFlip.hpp
        algorithms/LineBaseFlip/LineBaseFlip.cpp
        algorithms/LineClip/LineClip.hpp
        algorithms/LineClip/LineClip.cpp
        algorithms/LineExtend/LineExtend.hpp
        algorithms/LineExtend/LineExtend.cpp
        algorithms/LineCurvature/LineCurvature.hpp
        algorithms/LineCurvature/LineCurvature.cpp
        algorithms/LineLength/LineLength.hpp
        algorithms/LineLength/LineLength.cpp
        algorithms/LineResample/LineResample.hpp
        algorithms/LineResample/LineResample.cpp
        algorithms/LineSubsegment/LineSubsegment.hpp
        algorithms/LineSubsegment/LineSubsegment.cpp
        algorithms/LinePointExtraction/LinePointExtraction.hpp
        algorithms/LinePointExtraction/LinePointExtraction.cpp
        algorithms/MaskCentroid/MaskCentroid.hpp
        algorithms/MaskCentroid/MaskCentroid.cpp
        algorithms/MaskMedianFilter/MaskMedianFilter.hpp
        algorithms/MaskMedianFilter/MaskMedianFilter.cpp
        algorithms/MaskSkeletonize/MaskSkeletonize.hpp
        algorithms/MaskSkeletonize/MaskSkeletonize.cpp
        algorithms/MaskToLine/MaskToLine.hpp
        algorithms/MaskToLine/MaskToLine.cpp
        algorithms/RemoveLineOutliers/RemoveLineOutliers.hpp
        algorithms/RemoveLineOutliers/RemoveLineOutliers.cpp
        algorithms/SampleAtTick/SampleAtTick.hpp
        algorithms/SampleAtTick/SampleAtTick.cpp
        algorithms/SincInterpolation/SincInterpolation.hpp
        algorithms/SincInterpolation/SincInterpolation.cpp
        algorithms/TensorPCA/TensorPCA.hpp
        algorithms/TensorPCA/TensorPCA.cpp
        algorithms/TensorICA/TensorICA.hpp
        algorithms/TensorICA/TensorICA.cpp
        algorithms/TensorRobustPCA/TensorRobustPCA.hpp
        algorithms/TensorRobustPCA/TensorRobustPCA.cpp
        algorithms/TensorCentralDifference/TensorCentralDifference.hpp
        algorithms/TensorCentralDifference/TensorCentralDifference.cpp
        algorithms/TensorTemporalNeighbors/TensorTemporalNeighbors.hpp
        algorithms/TensorTemporalNeighbors/TensorTemporalNeighbors.cpp
        algorithms/TensorThreePointAngle/TensorThreePointAngle.hpp
        algorithms/TensorThreePointAngle/TensorThreePointAngle.cpp
        algorithms/TensorTSNE/TensorTSNE.hpp
        algorithms/TensorTSNE/TensorTSNE.cpp
        algorithms/AnalogDifference/AnalogDifference.hpp
        algorithms/AnalogDifference/AnalogDifference.cpp
        algorithms/ImputeShortGaps/ImputeShortGaps.hpp
        algorithms/ImputeShortGaps/ImputeShortGaps.cpp
        algorithms/AnalogToTensor/AnalogToTensor.hpp
        algorithms/AnalogToTensor/AnalogToTensor.cpp
        algorithms/TensorCAR/TensorCAR.hpp
        algorithms/TensorCAR/TensorCAR.cpp
        algorithms/TensorWhitening/TensorWhitening.hpp
        algorithms/TensorWhitening/TensorWhitening.cpp
        algorithms/TensorToAnalog/TensorToAnalog.hpp
        algorithms/TensorToAnalog/TensorToAnalog.cpp
        algorithms/SwindaleEventDetection/SwindaleEventDetection.hpp
        algorithms/SwindaleEventDetection/SwindaleEventDetection.cpp
        algorithms/SpikeWaveformExtraction/SpikeWaveformExtraction.hpp
        algorithms/SpikeWaveformExtraction/SpikeWaveformExtraction.cpp
        utils/NaNPolicy.hpp
        utils/DimReductionOutputBuilder.hpp
        utils/DimReductionOutputBuilder.cpp
        utils/MultichannelTemplateRealigner.hpp
        utils/MultichannelTemplateRealigner.cpp
        algorithms/RangeReductions/EventRangeReductions.hpp
        algorithms/RangeReductions/IntervalRangeReductions.hpp
        algorithms/RangeReductions/ValueRangeReductions.hpp
        algorithms/RangeReductions/RegisteredRangeReductions.hpp
        algorithms/RangeReductions/RegisteredRangeReductions.cpp
        algorithms/Temporal/NormalizeTime.hpp
        algorithms/Temporal/RegisteredTemporalTransforms.hpp
        algorithms/Temporal/RegisteredTemporalTransforms.cpp

        register_transformsv2_commands.hpp
        register_transformsv2_commands.cpp

        Commands/TransformsV2PipelineOutput.hpp
        Commands/TransformsV2PipelineOutput.cpp
        Commands/RunTransformsV2PipelineAtTime.hpp
        Commands/RunTransformsV2PipelineAtTime.cpp
        Commands/RunTransformsV2PipelineAtTimeUIHints.hpp
        Commands/RunTransformsV2Pipeline.hpp
        Commands/RunTransformsV2Pipeline.cpp
        Commands/RunTransformsV2PipelineUIHints.hpp
)

add_library(TransformsV2 STATIC ${TRANSFORM_V2_SOURCES})

set_target_properties(TransformsV2
    PROPERTIES
    WINDOWS_EXPORT_ALL_SYMBOLS OFF
)

target_include_directories(TransformsV2 PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    )

target_include_directories(TransformsV2 PRIVATE
        "${iir_SOURCE_DIR}"
    )

target_link_libraries(TransformsV2 PUBLIC NEURALYZER_GEOMETRY)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::TimeFrame)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::Entity)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::CoreMath)
target_link_libraries(TransformsV2 PUBLIC GatherResult)

target_link_libraries(TransformsV2 PUBLIC reflectcpp::reflectcpp)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::ParameterSchema)

target_link_libraries(TransformsV2 PRIVATE WhiskerToolbox::TensorData)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::LineData)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::MaskData)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::MediaData)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::AnalogTimeSeries)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::DigitalTimeSeries)
target_link_libraries(TransformsV2 PUBLIC WhiskerToolbox::PointData)

target_link_libraries(TransformsV2 PUBLIC DataManager) # DataTypeVariant, container type mapping utils
target_link_libraries(TransformsV2 PUBLIC CoreUtilities)
target_link_libraries(TransformsV2 PUBLIC Commands)
target_link_libraries(TransformsV2 PRIVATE MLCore) # TensorPCA → PCAOperation

# Optional LibTorch support for GPU-accelerated tensor transforms (e.g., TensorCAR).
# TENSOR_BACKEND_LIBTORCH is PRIVATE to avoid torch header pollution to consumers.
if(TENSOR_BACKEND_LIBTORCH)
    find_package(Torch REQUIRED)
    target_link_libraries(TransformsV2 PRIVATE ${TORCH_LIBRARIES})
    if(ENABLE_NEURALYZER_CUDA)
        if(TARGET CUDA::cupti)
            target_link_libraries(TransformsV2 PRIVATE CUDA::cupti)
        elseif(LINUX AND DEFINED TORCH_INSTALL_PREFIX)
            file(GLOB _torch_cupti_libs "${TORCH_INSTALL_PREFIX}/lib/libcupti*.so*")
            if(_torch_cupti_libs)
                target_link_libraries(TransformsV2 PRIVATE ${_torch_cupti_libs})
            endif()
        endif()
    endif()
    target_include_directories(TransformsV2 PRIVATE ${TORCH_INCLUDE_DIRS})
    target_compile_definitions(TransformsV2 PRIVATE TENSOR_BACKEND_LIBTORCH)
endif()

set_target_compiler_warnings(TransformsV2)

enable_whiskertoolbox_shared_pch(TransformsV2)
