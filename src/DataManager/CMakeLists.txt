

find_package(nlohmann_json CONFIG REQUIRED)
find_package(Eigen3 CONFIG REQUIRED)
find_package(reflectcpp CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

if (ENABLE_OPENCV)
# OPEN CV INTERFERES WITH TENSOR DATA. we need to import it first
    find_package(OpenCV CONFIG REQUIRED) 
endif()

find_package(Armadillo REQUIRED)

find_package(LAPACK REQUIRED)
find_package(OpenBLAS REQUIRED)

set(DATAMANAGER_SOURCES
        DataManager.hpp
        DataManager.cpp
        IPayloadProvider.hpp
        IO/JsonConfigLoading.hpp
        IO/JsonConfigLoading.cpp
        DataManagerSnapshot.hpp
        DataManagerSnapshot.cpp
        DataManagerTypes.hpp
        DataManagerTypes.cpp

        JsonPipeline/JsonPipelineInternal.hpp
        JsonPipeline/JsonPipelineIO.cpp
        JsonPipeline/JsonPipelineResolver.cpp
        JsonPipeline/JsonPipelineRunner.hpp
        JsonPipeline/JsonPipelineRunner.cpp
        JsonPipeline/JsonPipelineValidator.cpp

        Commands/MutationGuard.hpp
        Commands/MutationGuard.cpp

        utils/armadillo_wrap/analog_armadillo.hpp
        utils/armadillo_wrap/analog_armadillo.cpp
        utils/DataManagerKeys.hpp
        utils/DataManagerKeys.cpp
        utils/DataManagerTemporalSubset.hpp
        utils/DataManagerTemporalSubset.cpp
        utils/DataManagerMerge.hpp
        utils/DataManagerMerge.cpp
        utils/TimeIndexExtractor.hpp
        utils/TimeIndexExtractor.cpp
        utils/DerivedTimeFrame.hpp
        utils/DerivedTimeFrame.cpp
        utils/JsonDataLoadExpansion.hpp
        utils/JsonDataLoadExpansion.cpp
        utils/ContainerElementMapping.hpp
        utils/ContainerTypeIndex.hpp
        utils/ContainerTypeIndex.cpp
        utils/DataTypeIndexBridge.hpp
        utils/DataTypeIndexBridge.cpp
        utils/filter/FilterFactory.hpp
        utils/filter/FilterFactory.cpp
        utils/filter/FilterImplementations.hpp
        utils/filter/IFilter.hpp
        utils/filter/ZeroPhaseDecorator.hpp        
        utils/TableView/core/ExecutionPlan.h
        utils/TableView/core/ExecutionPlan.cpp
        utils/TableView/core/RowDescriptor.h
        utils/TableView/core/TableView.h
        utils/TableView/core/TableView.cpp
        utils/TableView/core/TableViewBuilder.h
        utils/TableView/core/TableViewBuilder.cpp


        utils/TableView/TableInfo.hpp
        utils/TableView/TableEvents.hpp
        utils/TableView/TableRegistry.hpp
        utils/TableView/TableRegistry.cpp
        utils/TableView/columns/IColumn.h
        utils/TableView/columns/Column.h
        utils/TableView/columns/Column.cpp
        utils/TableView/columns/ColumnTypeInfo.hpp

        utils/TableView/pipeline/TablePipeline.hpp
        utils/TableView/pipeline/TablePipeline.cpp

        utils/TableView/interfaces/IAnalogSource.h
        utils/TableView/interfaces/IRowSelector.h
        utils/TableView/interfaces/IRowSelector.cpp
        utils/TableView/interfaces/IColumnComputer.h
        utils/TableView/interfaces/IMultiColumnComputer.h
        utils/TableView/interfaces/MultiComputerOutputView.hpp

        utils/TableView/adapters/AnalogDataAdapter.h
        utils/TableView/adapters/AnalogDataAdapter.cpp
        utils/TableView/adapters/DataManagerExtension.h
        utils/TableView/adapters/DataManagerExtension.cpp

        utils/TableView/computers/IntervalReductionComputer.h
        utils/TableView/computers/IntervalReductionComputer.cpp
        utils/TableView/computers/IntervalOverlapComputer.h
        utils/TableView/computers/IntervalOverlapComputer.cpp
        utils/TableView/computers/IntervalPropertyComputer.h 
        utils/TableView/computers/IntervalPropertyComputer.cpp
        utils/TableView/computers/EventInIntervalComputer.h
        utils/TableView/computers/EventInIntervalComputer.cpp
        utils/TableView/computers/TimestampValueComputer.h
        utils/TableView/computers/TimestampValueComputer.cpp
        utils/TableView/computers/LineLengthComputer.h
        utils/TableView/computers/LineSamplingMultiComputer.h
        utils/TableView/computers/LineTimestampComputer.h
        utils/TableView/computers/AnalogTimestampOffsetsMultiComputer.h
        utils/TableView/computers/AnalogTimestampOffsetsMultiComputer.cpp
        utils/TableView/computers/AnalogSliceGathererComputer.h
        utils/TableView/computers/TimestampInIntervalComputer.h
        utils/TableView/computers/TimestampInIntervalComputer.cpp
        utils/TableView/computers/StandardizeComputer.h

        utils/TableView/ComputerRegistry.cpp 
        utils/TableView/ComputerRegistry.hpp
        utils/TableView/ComputerRegistryTypes.hpp

        utils/TableView/transforms/ITableTransform.hpp
        utils/TableView/transforms/PCATransform.hpp
        utils/TableView/transforms/PCATransform.cpp

        transforms/data_transforms.cpp
        transforms/data_transforms.hpp
        transforms/grouping_transforms.hpp
        transforms/utils/index_grouping.hpp
        transforms/TransformRegistry.hpp
        transforms/TransformRegistry.cpp
        transforms/TransformPipeline.hpp
        transforms/TransformPipeline.cpp
        transforms/ParameterFactory.hpp
        transforms/ParameterFactory.cpp
        transforms/AnalogTimeSeries/Analog_Event_Threshold/analog_event_threshold.cpp
        transforms/AnalogTimeSeries/Analog_Event_Threshold/analog_event_threshold.hpp
        transforms/AnalogTimeSeries/AnalogFilter/analog_filter.cpp
        transforms/AnalogTimeSeries/AnalogFilter/analog_filter.hpp
        transforms/AnalogTimeSeries/Analog_Interval_Peak/analog_interval_peak.cpp
        transforms/AnalogTimeSeries/Analog_Interval_Peak/analog_interval_peak.hpp
        transforms/AnalogTimeSeries/Analog_Interval_Threshold/analog_interval_threshold.cpp
        transforms/AnalogTimeSeries/Analog_Interval_Threshold/analog_interval_threshold.hpp
        transforms/AnalogTimeSeries/AnalogHilbertPhase/analog_hilbert_phase.hpp
        transforms/AnalogTimeSeries/AnalogHilbertPhase/analog_hilbert_phase.cpp
        transforms/AnalogTimeSeries/Analog_Scaling/analog_scaling.cpp
        transforms/AnalogTimeSeries/Analog_Scaling/analog_scaling.hpp
        transforms/DigitalIntervalSeries/Digital_Interval_Group/digital_interval_group.cpp
        transforms/DigitalIntervalSeries/Digital_Interval_Group/digital_interval_group.hpp
        transforms/DigitalIntervalSeries/Digital_Interval_Boolean/digital_interval_boolean.cpp
        transforms/DigitalIntervalSeries/Digital_Interval_Boolean/digital_interval_boolean.hpp
        transforms/Lines/Line_Angle/line_angle.hpp
        transforms/Lines/Line_Angle/line_angle.cpp
        transforms/Lines/Line_Min_Point_Dist/line_min_point_dist.hpp
        transforms/Lines/Line_Min_Point_Dist/line_min_point_dist.cpp
        transforms/Lines/Line_Proximity_Grouping/line_proximity_grouping.cpp
        transforms/Lines/Line_Proximity_Grouping/line_proximity_grouping.hpp
        transforms/Lines/Line_Kalman_Grouping/line_kalman_grouping.cpp
        transforms/Lines/Line_Kalman_Grouping/line_kalman_grouping.hpp
        transforms/Lines/Line_Index_Grouping/line_index_grouping.cpp
        transforms/Lines/Line_Index_Grouping/line_index_grouping.hpp
        transforms/Lines/Line_Group_To_Intervals/line_group_to_intervals.cpp
        transforms/Lines/Line_Group_To_Intervals/line_group_to_intervals.hpp
        transforms/Lines/Line_Alignment/line_alignment.hpp
        transforms/Lines/Line_Alignment/line_alignment.cpp
        transforms/Lines/Line_Outlier_Detection/line_outlier_detection.cpp
        transforms/Lines/Line_Outlier_Detection/line_outlier_detection.hpp
        transforms/Lines/Line_Base_Flip/line_base_flip.hpp
        transforms/Lines/Line_Base_Flip/line_base_flip.cpp
        transforms/Lines/Line_Resample/line_resample.cpp
        transforms/Lines/Line_Resample/line_resample.hpp
        transforms/Lines/Line_Curvature/line_curvature.cpp
        transforms/Lines/Line_Curvature/line_curvature.hpp
        transforms/Lines/Line_Subsegment/line_subsegment.cpp
        transforms/Lines/Line_Subsegment/line_subsegment.hpp
        transforms/Lines/Line_Point_Extraction/line_point_extraction.cpp
        transforms/Lines/Line_Point_Extraction/line_point_extraction.hpp
        transforms/Lines/Line_Clip/line_clip.cpp
        transforms/Lines/Line_Clip/line_clip.hpp
        transforms/Lines/Line_Extend/line_extend.cpp
        transforms/Lines/Line_Extend/line_extend.hpp
        transforms/Points/Point_Particle_Filter/point_particle_filter.cpp
        transforms/Points/Point_Particle_Filter/point_particle_filter.hpp
        transforms/Masks/Mask_Area/mask_area.cpp
        transforms/Masks/Mask_Area/mask_area.hpp
        transforms/Masks/Mask_Centroid/mask_centroid.cpp
        transforms/Masks/Mask_Centroid/mask_centroid.hpp
        transforms/Masks/Mask_Connected_Component/mask_connected_component.cpp
        transforms/Masks/Mask_Connected_Component/mask_connected_component.hpp
        transforms/Masks/Mask_Hole_Filling/mask_hole_filling.cpp
        transforms/Masks/Mask_Hole_Filling/mask_hole_filling.hpp
        transforms/Masks/Mask_Median_Filter/mask_median_filter.cpp
        transforms/Masks/Mask_Median_Filter/mask_median_filter.hpp
        transforms/Masks/Mask_Principal_Axis/mask_principal_axis.cpp
        transforms/Masks/Mask_Principal_Axis/mask_principal_axis.hpp
        transforms/Masks/Mask_To_Line/mask_to_line.cpp
        transforms/Masks/Mask_To_Line/mask_to_line.hpp
        transforms/Masks/Mask_Skeletonize/mask_skeletonize.cpp
        transforms/Masks/Mask_Skeletonize/mask_skeletonize.hpp
        transforms/Media/whisker_tracing.cpp
        transforms/Media/whisker_tracing.hpp

        # Entity invariant diagnostic checker & TimeEntity group query utilities
        Entity/EntityInvariantChecker.hpp
        Entity/EntityInvariantChecker.cpp
        Entity/TimeEntityGroupQueries.hpp
        Entity/TimeEntityGroupQueries.cpp

        # Lineage subsystem (only DataManager-specific files remain here)
        # LineageTypes.hpp and LineageRegistry.hpp/cpp moved to Entity library
        # EntityResolver now uses composition with LineageResolver from Entity
        Lineage/DataManagerEntityDataSource.hpp
        Lineage/DataManagerEntityDataSource.cpp
        Lineage/EntityResolver.hpp
        Lineage/EntityResolver.cpp
        Lineage/LineageRecorder.hpp
        Lineage/LineageRecorder.cpp
)


set_property(GLOBAL PROPERTY DATAMANAGER_TEST_SOURCES "")

add_library(DataManager STATIC ${DATAMANAGER_SOURCES})

target_include_directories(DataManager PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>" # State Estimation
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    )
target_include_directories(DataManager SYSTEM PUBLIC
        "${iir_SOURCE_DIR}"
    )

target_link_libraries(DataManager PUBLIC NEURALYZER_GEOMETRY)
target_link_libraries(DataManager PUBLIC WhiskerToolbox::ObserverData)
target_link_libraries(DataManager PUBLIC WhiskerToolbox::TimeFrame)
target_link_libraries(DataManager PUBLIC WhiskerToolbox::Entity)
target_link_libraries(DataManager PRIVATE WhiskerToolbox::CoreMath)
target_link_libraries(DataManager PUBLIC CoreUtilities) # used in 
target_link_libraries(DataManager PUBLIC TransformTypes)

target_link_libraries(DataManager PRIVATE StateEstimation)

target_link_libraries(DataManager PUBLIC nlohmann_json::nlohmann_json)
target_link_libraries(DataManager PRIVATE spdlog::spdlog)
target_link_libraries(DataManager PUBLIC reflectcpp::reflectcpp)
target_link_libraries(DataManager PUBLIC WhiskerToolbox::ParameterSchema)

target_link_libraries(DataManager PRIVATE Whisker-Analysis)

target_link_libraries(DataManager PUBLIC iir::iir)

target_link_libraries(DataManager PRIVATE WhiskerToolbox::TensorData)
target_link_libraries(DataManager PRIVATE WhiskerToolbox::LineData)
target_link_libraries(DataManager PRIVATE WhiskerToolbox::MaskData)
target_link_libraries(DataManager PRIVATE WhiskerToolbox::MediaData)
target_link_libraries(DataManager PRIVATE WhiskerToolbox::AnalogTimeSeries)
target_link_libraries(DataManager PRIVATE WhiskerToolbox::DigitalTimeSeries)
target_link_libraries(DataManager PRIVATE WhiskerToolbox::PointData)

target_link_libraries(DataManager PUBLIC DataTypeEnum)
target_link_libraries(DataManager PUBLIC DataTypeTraits)

if(ENABLE_OPENCV)
    target_link_libraries(DataManager PRIVATE ImageProcessing)
endif()

target_link_libraries(DataManager PRIVATE DataManagerIO)

#It is important to put these last to avoid linker errors with no OpenCV
#I don't know exactly why
target_link_libraries(DataManager PRIVATE armadillo)
target_link_libraries(DataManager PRIVATE LAPACK::LAPACK)
target_link_libraries(DataManager PRIVATE OpenBLAS::OpenBLAS)

target_link_libraries(DataManager PRIVATE Commands)


set_target_compiler_warnings(DataManager)

set_target_properties(DataManager PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)
enable_whiskertoolbox_pch(DataManager)