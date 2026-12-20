if (APPLE)
    message(STATUS "Testing Currenly not supported on MacOS")
    return()
endif()

if (WIN32)
    message(STATUS "Testing Currenly not supported on Windows")
    return()
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})

get_property(DATAMANAGER_TEST_SOURCES_TEMP GLOBAL PROPERTY DATAMANAGER_TEST_SOURCES)
message(STATUS ${DATAMANAGER_TEST_SOURCES_TEMP})

add_executable(test_data_manager

       ${CMAKE_SOURCE_DIR}/tests/shared/RegisterCommandsListener.cpp
       test_data_manager.cpp

        ragged_storage_test.cpp
        ragged_out_of_order_append.test.cpp
        ragged_analog_storage_test.cpp
        digital_event_storage_test.cpp
        digital_interval_storage_test.cpp

        utils/TimeSeriesConcepts.test.cpp
        utils/TimeSeriesFilters.test.cpp
        utils/ContainerTypeIndex.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TimeIndexExtractor.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/DataManagerTemporalSubset.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/DataManagerMerge.test.cpp

        test_filename_timeframe.cpp
        test_upsampled_timeframe.cpp
        test_tableview.cpp
        test_data_manager_fixtures.cpp
        test_entitygroupmanager.cpp
        
        # Builder tests
        fixtures/test_builders.cpp
        fixtures/test_stochastic.cpp

        # Whisker-contact scenario tests
        test_whisker_contact_scenario.cpp

        # Shared RaggedTimeSeries tests (templated across LineData, MaskData, PointData)
        ragged_shared_unit.test.cpp
        ragged_entity_integration.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataManager/Lineage/EntityResolver.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/Lineage/DataManagerEntityDataSource.test.cpp

        Lineage/test_lineage_recorder.test.cpp

        # DataManagerSnapshot tests
        ${CMAKE_SOURCE_DIR}/src/DataManager/DataManagerSnapshot.test.cpp

        test_time_entity.cpp
        test_time_entity_groups.cpp
       JsonPipelineRunner.test.cpp
       json_data_load_expansion.test.cpp
       test_default_timeframe_fallback.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataObjects/AnalogTimeSeries/Analog_Time_Series.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/AnalogTimeSeries/utils/statistics.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataObjects/DigitalTimeSeries/Digital_Event_Series.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/DigitalTimeSeries/Digital_Interval_Series.test.cpp


        ${CMAKE_SOURCE_DIR}/src/DataObjects/Lines/Line_Data.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Points/Point_Data.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataObjects/Masks/Mask_Data.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Masks/utils/connected_component.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Masks/utils/hole_filling.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Masks/utils/median_filter.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Masks/utils/skeletonize.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Masks/utils/distance_transform.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Masks/utils/medial_axis_skeletonize.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Masks/utils/mask_utils.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/AnalogSliceGathererComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/EventInIntervalComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/IntervalOverlapComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/IntervalPropertyComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/IntervalReductionComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/LineSamplingMultiComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/AnalogTimestampOffsetsMultiComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/TimestampInIntervalComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/TimestampValueComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/LineTimestampComputer.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/computers/LineLengthComputer.test.cpp
        
        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/TableView/transforms/PCATransform.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataManager/utils/filter/NewFilterInterface.test.cpp

        # Integration tests in tests/DataManager/TableView/
        TableView/multisample_data.test.cpp

        ${DATAMANAGER_TEST_SOURCES_TEMP}

        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/AnalogTimeSeries/Analog_Event_Threshold/analog_event_threshold.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/AnalogTimeSeries/Analog_Interval_Peak/analog_interval_peak.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/AnalogTimeSeries/AnalogFilter/analog_filter.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/AnalogTimeSeries/AnalogHilbertPhase/analog_hilbert_phase.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/AnalogTimeSeries/Analog_Interval_Threshold/analog_interval_threshold.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/AnalogTimeSeries/Analog_Scaling/analog_scaling.test.cpp
        
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/DigitalIntervalSeries/Digital_Interval_Group/digital_interval_group.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/DigitalIntervalSeries/Digital_Interval_Boolean/digital_interval_boolean.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Alignment/line_alignment.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Angle/line_angle.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Base_Flip/line_base_flip.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Clip/line_clip.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Extend/line_extend.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Curvature/line_curvature.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Min_Point_Dist/line_min_point_dist.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Point_Extraction/line_point_extraction.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/progress_callback_throttle.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Resample/line_resample.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Subsegment/line_subsegment.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Proximity_Grouping/line_proximity_grouping.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Kalman_Grouping/line_kalman_grouping.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Outlier_Detection/line_outlier_detection.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Index_Grouping/line_index_grouping.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Lines/Line_Group_To_Intervals/line_group_to_intervals.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Points/Point_Particle_Filter/point_particle_filter.test.cpp

        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Masks/Mask_Area/mask_area.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Masks/Mask_Centroid/mask_centroid.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Masks/Mask_Connected_Component/mask_connected_component.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Masks/Mask_Hole_Filling/mask_hole_filling.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Masks/Mask_Median_Filter/mask_median_filter.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Masks/Mask_Principal_Axis/mask_principal_axis.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Masks/Mask_Skeletonize/mask_skeletonize.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataManager/transforms/Masks/Mask_To_Line/mask_to_line.test.cpp

        # IO tests (legacy location - to be migrated)
        IO/line_data_csv.test.cpp
        IO/batch_loading.test.cpp
        IO/atomic_write.test.cpp
        IO/saver_registry.test.cpp
        IO/loader_registry.test.cpp
        IO/json_python_environment_config.test.cpp
        
        # IO Integration tests (format-centric organization)
        IO/formats/CSV/analog/analog_csv_integration.test.cpp
        IO/formats/CSV/analog/analog_csv_unit.test.cpp
        IO/formats/CSV/digitalevents/digital_event_csv_integration.test.cpp
        IO/formats/CSV/digitalevents/digital_event_csv_unit.test.cpp
        IO/formats/CSV/digitalintervals/digital_interval_csv_integration.test.cpp
        IO/formats/CSV/digitalintervals/digital_interval_csv_unit.test.cpp
        IO/formats/CSV/digitalintervals/digital_interval_binary_state_integration.test.cpp
        IO/formats/CSV/digitalintervals/MultiColumnBinaryCSV.test.cpp
        IO/formats/CSV/points/point_csv_integration.test.cpp
        IO/formats/CSV/points/point_csv_unit.test.cpp
        IO/formats/CSV/lines/line_csv_unit.test.cpp
        IO/formats/CSV/masks/mask_csv_rle.test.cpp
        IO/formats/CSV/masks/mask_csv_rle_unit.test.cpp
        IO/formats/CSV/tensors/tensor_csv_roundtrip.test.cpp
        IO/formats/Numpy/tensordata/tensor_npy_roundtrip.test.cpp
        IO/formats/Binary/analog/analog_binary_integration.test.cpp
        IO/formats/Binary/analog/analog_binary_unit.test.cpp
        IO/formats/Binary/analog/analog_binary_tensor_backed.test.cpp
        IO/formats/Binary/digitalevents/digital_event_binary_integration.test.cpp
        IO/formats/Binary/digitalintervals/digital_interval_binary_integration.test.cpp
        
        # Loader tests
        loaders/test_analog_reflection.cpp

        ${CMAKE_SOURCE_DIR}/src/DataObjects/Tensors/DimensionDescriptor.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Tensors/RowDescriptor.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Tensors/storage/ArmadilloTensorStorage.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Tensors/storage/DenseTensorStorage.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Tensors/storage/LazyColumnTensorStorage.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Tensors/storage/TensorStorageWrapper.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Tensors/storage/LibTorchTensorStorage.test.cpp
        ${CMAKE_SOURCE_DIR}/src/DataObjects/Tensors/TensorData.test.cpp
)

# Add VideoData tests only if FFmpeg is enabled
if(ENABLE_FFMPEG)
    target_sources(test_data_manager PRIVATE test_video_data_manager.cpp)
    target_compile_definitions(test_data_manager PRIVATE ENABLE_FFMPEG)
    # VideoDataRegistration.cpp registers loaders via static init; whole-archive keeps them linked
    if(APPLE)
        target_link_libraries(test_data_manager PRIVATE -Wl,-force_load,$<TARGET_FILE:MediaData>)
    elseif(MSVC)
        target_link_options(test_data_manager PRIVATE /WHOLEARCHIVE:MediaData)
        target_link_libraries(test_data_manager PRIVATE MediaData)
    else()
        target_link_libraries(test_data_manager PRIVATE -Wl,--whole-archive MediaData -Wl,--no-whole-archive)
    endif()
endif()

if(ENABLE_CAPNPROTO)
    target_sources(test_data_manager PRIVATE
        IO/line_data_binary.test.cpp
        IO/formats/CapnProto/line_binary_unit.test.cpp
    )
    target_link_libraries(test_data_manager PRIVATE DataManagerIO_CapnProto)
    target_compile_definitions(test_data_manager PRIVATE ENABLE_CAPNPROTO)
endif()

if(ENABLE_HDF5)
    target_sources(test_data_manager PRIVATE IO/line_data_hdf5.test.cpp)
    target_sources(test_data_manager PRIVATE IO/formats/HDF5/hdf5_bitpacked_digital.test.cpp)
    target_link_libraries(test_data_manager PRIVATE DataManagerHDF5)
    target_compile_definitions(test_data_manager PRIVATE ENABLE_HDF5)
endif()

if(ENABLE_OPENCV)
    target_sources(test_data_manager PRIVATE
        IO/mask_data_image.test.cpp
        IO/formats/OpenCV/masks/mask_opencv_unit.test.cpp
    )
    target_link_libraries(test_data_manager PRIVATE DataManagerOpenCV)
    target_compile_definitions(test_data_manager PUBLIC ENABLE_OPENCV)
endif()

if(ENABLE_PARQUET)
    target_sources(test_data_manager PRIVATE
        IO/formats/Parquet/parquet_wave1.test.cpp
    )
    target_link_libraries(test_data_manager PRIVATE DataManagerIO_Parquet)
    target_compile_definitions(test_data_manager PRIVATE ENABLE_PARQUET)
endif()

target_link_libraries(test_data_manager PRIVATE Catch2::Catch2WithMain)

target_link_libraries(test_data_manager PRIVATE DataManager)

#Command tests
target_link_libraries(test_data_manager PRIVATE Commands)
target_link_libraries(test_data_manager PRIVATE DataSynthesizer)
target_link_libraries(test_data_manager PRIVATE TransformsV2)
target_link_libraries(test_data_manager PRIVATE DeepLearning)


target_link_libraries(test_data_manager PRIVATE DataManagerIO)
target_link_libraries(test_data_manager PRIVATE DataManagerNumpy)
target_link_libraries(test_data_manager PRIVATE Whisker-Analysis)
target_link_libraries(test_data_manager PRIVATE TensorData)
target_link_libraries(test_data_manager PRIVATE DataTypeTraits)
target_link_libraries(test_data_manager PRIVATE RaggedTimeSeries)
target_link_libraries(test_data_manager PRIVATE TransformTypes)

# When LibTorch is available, enable LibTorch-specific tests.
# TENSOR_BACKEND_LIBTORCH is defined PRIVATE on TensorData to avoid
# torch's CHECK macro conflicting with Catch2's CHECK in general consumers.
# For the test target, we explicitly opt in so the #ifdef-guarded test sections compile.
# We also link the torch imported target (which carries INTERFACE_INCLUDE_DIRECTORIES)
# so that <torch/torch.h> can be found.
if(TENSOR_BACKEND_LIBTORCH)
    find_package(Torch REQUIRED)
    target_compile_definitions(test_data_manager PRIVATE TENSOR_BACKEND_LIBTORCH)
    target_link_libraries(test_data_manager PRIVATE torch ${TORCH_LIBRARIES})
    if (ENABLE_NEURALYZER_CUDA)
        target_link_libraries(test_data_manager PRIVATE CUDA::cupti)
    endif()

    target_include_directories(test_data_manager PRIVATE ${TORCH_INCLUDE_DIRS})
endif()

target_include_directories(test_data_manager PRIVATE
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataManager>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/..>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/tests/DataManager>"
)

if (APPLE)
    set_target_properties(test_data_manager PROPERTIES
            BUILD_RPATH "${CMAKE_BINARY_DIR};${CMAKE_BINARY_DIR}/_deps/catch2-build/src"
            INSTALL_RPATH "@executable_path/../Frameworks"
    )
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

endif()

if (ENABLE_DETAILED_TEST_DISCOVERY)
    if (WIN32)
        catch_discover_tests(test_data_manager
                DL_PATHS
                "$ENV{PATH}"
                "${CMAKE_BINARY_DIR}"
        )
    else()
        catch_discover_tests(test_data_manager)
    endif()
else()
    add_test(NAME test_data_manager_all
        COMMAND test_data_manager
        )
endif()
#[[
Copy Test Files
]]#

file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/data)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/data/Media)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/data/Points)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/data/Analog)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/data/DigitalIntervals)

function(copy_files TARGET_NAME SOURCE_DIR DEST_DIR FILES)
    foreach(FILE ${FILES})
        add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy
                ${SOURCE_DIR}/${FILE}
                ${DEST_DIR}/${FILE})
    endforeach()
endfunction()

set(DATA_FILES_TO_COPY
        "test_config.json"
        "Media/test_each_frame_number.mp4"
        "Points/test_point.csv"
        "Analog/single_column.csv"
        "DigitalEvents/events.csv"
        "Points/dlc_test.csv"
        "DigitalIntervals/jun_test.dat"
)

copy_files(test_data_manager
        ${CMAKE_CURRENT_SOURCE_DIR}/data
        ${CMAKE_CURRENT_BINARY_DIR}/data
        "${DATA_FILES_TO_COPY}"
)

enable_whiskertoolbox_test_pch(test_data_manager)

add_executable(test_cow_view_safety
        cow_view_safety.test.cpp
)

target_link_libraries(test_cow_view_safety PRIVATE
        Catch2::Catch2WithMain
        AnalogTimeSeries
        DigitalTimeSeries
        PointData
        LineData
        MaskData
        RaggedTimeSeries
        TensorData
        Entity
        TimeFrame
        GatherResult
)

if(ENABLE_DETAILED_TEST_DISCOVERY)
    catch_discover_tests(test_cow_view_safety)
else()
    add_test(NAME test_cow_view_safety_all
            COMMAND test_cow_view_safety
    )
endif()

set_target_compiler_warnings(test_cow_view_safety)
enable_whiskertoolbox_shared_test_pch(test_cow_view_safety)

if(ENABLE_SPIKE2_SONPY)
    add_executable(test_spike2_python_loader
        IO/spike2_python_loader.test.cpp
    )

    target_link_libraries(test_spike2_python_loader PRIVATE
        Catch2::Catch2WithMain
        DataManagerIO_Spike2SonPy
        WhiskerToolbox::PythonRuntime
        WhiskerToolbox::AnalogTimeSeries
        WhiskerToolbox::DigitalTimeSeries
    )

    add_custom_command(TARGET test_spike2_python_loader POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/resources/python
            ${CMAKE_CURRENT_BINARY_DIR}/resources/python
    )

    if(ENABLE_DETAILED_TEST_DISCOVERY)
        catch_discover_tests(test_spike2_python_loader PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
    else()
        add_test(NAME test_spike2_python_loader_all
            COMMAND test_spike2_python_loader
        )
        set_property(TEST test_spike2_python_loader_all
            PROPERTY ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
        )
    endif()

    set_target_compiler_warnings(test_spike2_python_loader)
    enable_whiskertoolbox_shared_test_pch(test_spike2_python_loader)
endif()

add_executable(profile_dlc profile_dlc.cpp)
target_link_libraries(profile_dlc PRIVATE DataManagerIO)
target_include_directories(profile_dlc PRIVATE
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataManager>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/..>"
)

add_executable(profile_line profile_line.cpp)
target_link_libraries(profile_line PRIVATE DataManagerIO)
target_include_directories(profile_line PRIVATE
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/DataManager>"
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/..>"
)
