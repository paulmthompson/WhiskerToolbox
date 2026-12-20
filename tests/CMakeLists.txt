Include(FetchContent)

FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        v3.7.1 # or a later release
)

FetchContent_MakeAvailable(Catch2)

list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)

include(Catch)

add_subdirectory(Observer)
add_subdirectory(TimeFrame)
add_subdirectory(TimeController)
add_subdirectory(Entity)
add_subdirectory(CoreGeometry)
add_subdirectory(CoreMath)
add_subdirectory(CoreUtilities)
add_subdirectory(ParameterSchema)
add_subdirectory(Diagnostics)
add_subdirectory(CorePlotting)
add_subdirectory(SpatialIndex)

#Some stack smashing errors occur when linking the StateEstimation tests with ASAN AND COVERAGE on with gcc-debug.
if (NOT enableAddressSanitizer AND NOT CODE_COVERAGE)
    add_subdirectory(StateEstimation)
endif()

add_subdirectory(DataManager)
add_subdirectory(DataManagerPipelineRunner)
add_subdirectory(TriageSession)
add_subdirectory(GatherResult)
add_subdirectory(PlotDataExport)

add_subdirectory(TransformsV2)
add_subdirectory(TensorDesign)
add_subdirectory(DataSynthesizer)

add_subdirectory(MLCore)

add_subdirectory(PlottingSVG)

add_subdirectory(DeepLearning)
add_subdirectory(python_bindings)
add_subdirectory(Commands)
if (ENABLE_UI)
        add_subdirectory(PlottingOpenGL)
        add_subdirectory(WhiskerToolbox)
endif()

if (ENABLE_FUZZ_TESTING)
        add_subdirectory(fuzz)
endif()

