#=============================
# Preamble
#=============================
cmake_minimum_required(VERSION 3.25)

# CapnProto data format support - MUST be before project() call
option(ENABLE_CAPNPROTO "Enable CapnProto serialization support for data loading/saving" ON)

# HDF5 data format support - MUST be before project() call
option(ENABLE_HDF5 "Enable HDF5 support for data loading/saving" ON)

# Apache Parquet data format support - MUST be before project() call
option(ENABLE_PARQUET "Enable Apache Parquet support for data loading/saving" OFF)

# FFmpeg video support - MUST be before project() call
option(ENABLE_FFMPEG "Enable FFmpeg support for video loading/saving" ON)

# Tensor backend selection - MUST be before project() call
option(TENSOR_BACKEND_LIBTORCH "Use LibTorch as tensor backend (enables deep learning)" ON)

option(ENABLE_OPENCV "Enable OpenCV support for image mask loading/saving" ON)

option(ENABLE_UI "Enable UI" ON)

option(BUNDLE_PYTHON "Bundle Python interpreter and dependencies for Python API support" ON)

option(ENABLE_BENCHMARK "Enable benchmark support" OFF)

option(ENABLE_DETAILED_TEST_DISCOVERY "Enable detailed test discovery output" OFF)

option(ENABLE_ORTOOLS "Enable OR-Tools support for min-cost flow tracking" ON)

option(ENABLE_TIME_TRACE "Enable Clang -ftime-trace for build time profiling" OFF)

option(ENABLE_FUZZ_TESTING "Enable fuzz testing with Google FuzzTest (Clang only)" ON)

option(ENABLE_OPTIMIZATION_REPORTS "Enable compiler optimization reports (Clang only)" OFF)

option(ENABLE_NEURALYZER_CUDA "Build with Neuralyzer CUDA support" OFF)

# Configure vcpkg features based on CMake options - MUST be before project() call
set(VCPKG_MANIFEST_FEATURES "")
if(ENABLE_CAPNPROTO)
    list(APPEND VCPKG_MANIFEST_FEATURES "capnproto")
    message(STATUS "CapnProto support: ENABLED")
else()
    message(STATUS "CapnProto support: DISABLED")
endif()

if(ENABLE_HDF5)
    list(APPEND VCPKG_MANIFEST_FEATURES "hdf5")
    message(STATUS "HDF5 support: ENABLED")
else()
    message(STATUS "HDF5 support: DISABLED")
endif()

if(ENABLE_PARQUET)
    list(APPEND VCPKG_MANIFEST_FEATURES "parquet")
    message(STATUS "Parquet support: ENABLED")
else()
    message(STATUS "Parquet support: DISABLED")
endif()

if(ENABLE_FFMPEG)
    list(APPEND VCPKG_MANIFEST_FEATURES "ffmpeg")
    message(STATUS "FFmpeg support: ENABLED")
else()
    message(STATUS "FFmpeg support: DISABLED")
endif()

if(BUNDLE_PYTHON)
    list(APPEND VCPKG_MANIFEST_FEATURES "bundlepython")
    message(STATUS "Python vcpkg ENABLED")
else()
    message(STATUS "Python vcpkg DISABLED")
endif()

if(ENABLE_OPENCV)
   # list(APPEND VCPKG_MANIFEST_FEATURES "opencv") // Not ready to do this yet
    message(STATUS "OpenCV support: ENABLED")
else()
    message(STATUS "OpenCV support: DISABLED")
endif()

if(ENABLE_UI)
    list(APPEND VCPKG_MANIFEST_FEATURES "ui")
    message(STATUS "UI support: ENABLED")
else()
    message(STATUS "UI support: DISABLED")
endif()

if(TENSOR_BACKEND_LIBTORCH)
    message(STATUS "Tensor backend: LibTorch (deep learning enabled)")
else()
    message(STATUS "Tensor backend: Armadillo (lightweight, no deep learning)")
endif()

if(ENABLE_ORTOOLS)
    message(STATUS "OR-Tools support: ENABLED")
    list(APPEND VCPKG_MANIFEST_FEATURES "ortools")
else()
    message(STATUS "OR-Tools support: DISABLED")
endif()

if(ENABLE_FUZZ_TESTING)
   # if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
   #     message(FATAL_ERROR "Fuzz testing requires Clang compiler")
   # endif()
    message(STATUS "Fuzz testing: ENABLED")
else()
    message(STATUS "Fuzz testing: DISABLED")
endif()

message(STATUS "VCPKG_MANIFEST_FEATURES: ${VCPKG_MANIFEST_FEATURES}")

project(BehaviorToolbox VERSION 0.5.0 LANGUAGES CXX)

include(CTest)

#=============================
# Project Wide Setup
#=============================

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

#[[
Best practice for looking for cmake modules cmake folder in root of the project
Currently, this project does not have any cmake modules
From Professional CMake Chapter 11 Modules
]]
list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_LIST_DIR}/cmake)

# Turn off automatic UI generation since this project is mixed
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTORCC OFF)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# NVCC does not support CUDA23, so cap the CUDA standard at 20.
# This prevents libtorch's find_package(Torch) from inheriting C++23
# and failing with "language dialect CUDA23 is not supported".
set(CMAKE_CUDA_STANDARD 20)

# CMake 3.18+ requires CUDA_ARCHITECTURES to be non-empty for CUDA targets.
# "native" (CMake 3.24+) auto-detects the GPU on the build machine.
set(CMAKE_CUDA_ARCHITECTURES all-major)

# Skip PyTorch's uncached nvcc GPU-detection try_run probe on every find_package(Torch).
# WhiskerToolbox links prebuilt LibTorch and has no local .cu targets.
if(NOT DEFINED ENV{TORCH_CUDA_ARCH_LIST})
    set(TORCH_CUDA_ARCH_LIST "Common" CACHE STRING "CUDA architectures for LibTorch")
endif()

include(enable_sanitizers)
include(CompilerWarnings)
include(set_rpath)
include(iwyu)
include(DataManagerUtils)
include(EnablePCH)

#only have coverage option on linux
if (LINUX)
    option(CODE_COVERAGE "Enable coverage reporting" OFF)
    if(CODE_COVERAGE)
        add_compile_options(--coverage -O0 -g)
        add_link_options(--coverage)
    endif()
endif()

#[[
Manifest mode from VCPKG will make all dependencies specified in vcpkg.json be associated and installed
with this particular project
]]
set(VCPKG_MANIFEST_MODE ON)
set(VCPKG_INSTALL_OPTIONS "--allow-unsupported")

#This is necessary to work on windows. A better way would be to define only the symbols that need to be exported
#set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
#set(CMAKE_SUPPORT_WINDOWS_EXPORT_ALL_SYMBOLS 1)

#Fix header linting on vscode
#e.g. add "compileCommands": "${workspaceFolder}/out/build/Clang/Release/compile_commands.json" to c_cpp_properties.json for Mac config
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Disable LTO when sanitizers are enabled to avoid false positive ODR violations
# Sanitizers register globals in each translation unit, and LTO can expose these as duplicates
if(NOT enableAddressSanitizer)
    #set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
    message(STATUS "Link-Time Optimization (LTO): ENABLED")
else()
    message(STATUS "Link-Time Optimization (LTO): DISABLED (incompatible with sanitizers)")
endif()

#=============================
# Externally Provided Content
#=============================

add_subdirectory(external)

#=============================
# Main Build Targets
#=============================

add_subdirectory(src)

#=============================
# Testing
#=============================

#[[
BUILD_TESTING is a cache variable that defaults to true which was defined by the CTest module
If we wish to run testing, we should add the tests subdirectory.
]]
if (BUILD_TESTING)
    add_subdirectory(tests)
endif()

#=============================
# Benchmarking
#=============================

if (ENABLE_BENCHMARK)
    add_subdirectory(benchmark)
endif()
