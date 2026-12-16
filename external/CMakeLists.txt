
set(CMAKE_INCLUDE_CURRENT_DIR ON)

include(FetchContent)
set(BUILD_TESTING OFF)

# Conditionally fetch ffmpeg_wrapper based on ENABLE_FFMPEG flag
if(ENABLE_FFMPEG)
    FetchContent_Declare(
      ffmpeg_wrapper
      GIT_REPOSITORY https://github.com/paulmthompson/ffmpeg_wrapper.git
      GIT_TAG 685217d03589ffd390fb98ffdd42c015bbae80c6
      SYSTEM
    )
endif()


if(ENABLE_ORTOOLS)
    if (LINUX)
        find_package(absl REQUIRED)
        find_package(Protobuf REQUIRED)
        
        FetchContent_Declare(
            ortools
            GIT_REPOSITORY https://github.com/google/or-tools.git
            GIT_TAG         v9.14
            GIT_SHALLOW 1
            SYSTEM
        )
        set(BUILD_SHARED_LIBS OFF) # disables dynamic(shared) library building
        set(BUILD_DEPS OFF)

        if(ENABLE_PARQUET)
            find_package(re2 CONFIG REQUIRED)
            set(BUILD_re2 OFF CACHE BOOL "Use vcpkg re2 shared with Arrow/Parquet" FORCE)
        else()
            set(BUILD_re2 ON CACHE BOOL "Build re2 inside OR-Tools" FORCE)
        endif()
        set(BUILD_Protobuf OFF)
        set(BUILD_absl OFF)
        
        set(USE_SCIP OFF)
        set(BUILD_soplex OFF)
        set(BUILD_SCIP OFF)
        set(USE_COINOR OFF)
        set(USE_HIGHS OFF)
        set(USE_PDLP OFF)
        set(USE_GLPK OFF)
        set(USE_CPLEX OFF)


        set(BUILD_SAMPLES OFF)
        set(BUILD_EXAMPLES OFF)
        set(BUILD_TESTING OFF)

        set(BUILD_FLATZINC OFF)
        # Keep MATH_OPT enabled as other components depend on it
        # set(BUILD_MATH_OPT OFF)
        
        # Disable all OR-Tools binaries/executables to avoid linking issues
        set(BUILD_CXX_SAMPLES OFF)
        set(BUILD_CXX_EXAMPLES OFF)
    elseif (APPLE)

        find_package(absl REQUIRED)
        find_package(Protobuf REQUIRED)
        
        FetchContent_Declare(
            ortools
            GIT_REPOSITORY https://github.com/google/or-tools.git
            GIT_TAG         v9.14
            GIT_SHALLOW 1
            SYSTEM
        )
        set(BUILD_SHARED_LIBS OFF) # disables dynamic(shared) library building
        set(BUILD_DEPS OFF)

        if(ENABLE_PARQUET)
            find_package(re2 CONFIG REQUIRED)
            set(BUILD_re2 OFF CACHE BOOL "Use vcpkg re2 shared with Arrow/Parquet" FORCE)
        else()
            set(BUILD_re2 ON CACHE BOOL "Build re2 inside OR-Tools" FORCE)
        endif()
        set(BUILD_Protobuf OFF)
        set(BUILD_absl OFF)
        
        set(USE_SCIP OFF)
        set(BUILD_soplex OFF)
        set(BUILD_SCIP OFF)
        set(USE_COINOR OFF)
        set(USE_HIGHS OFF)
        set(USE_PDLP OFF)
        set(USE_GLPK OFF)
        set(USE_CPLEX OFF)


        set(BUILD_SAMPLES OFF)
        set(BUILD_EXAMPLES OFF)
        set(BUILD_TESTING OFF)

        set(BUILD_FLATZINC OFF)
        
        # Disable all OR-Tools binaries/executables to avoid linking issues
        set(BUILD_CXX_SAMPLES OFF)
        set(BUILD_CXX_EXAMPLES OFF)
    elseif (WIN32)

      find_package(absl REQUIRED)
      find_package(Protobuf REQUIRED)
      find_package(Boost COMPONENTS serialization multiprecision)

      FetchContent_Declare(
          ortools
          GIT_REPOSITORY https://github.com/google/or-tools.git
          GIT_TAG         v9.14
          GIT_SHALLOW 1
          SYSTEM
        )
      set(BUILD_SHARED_LIBS OFF) # disables dynamic(shared) library building
      set(BUILD_DEPS OFF)

      if(ENABLE_PARQUET)
          find_package(re2 CONFIG REQUIRED)
          set(BUILD_re2 OFF CACHE BOOL "Use vcpkg re2 shared with Arrow/Parquet" FORCE)
      else()
          set(BUILD_re2 ON CACHE BOOL "Build re2 inside OR-Tools" FORCE)
      endif()
      set(BUILD_Protobuf OFF)
      set(BUILD_absl OFF)

      #set(BUILD_BZip2 ON)
      set(BUILD_BZip2 OFF)

      set(USE_SCIP OFF)
      set(BUILD_soplex OFF)
      set(BUILD_SCIP OFF)
      set(USE_COINOR OFF)
      set(USE_HIGHS OFF)
      set(USE_PDLP OFF)
      set(USE_GLPK OFF)
      set(USE_CPLEX OFF)

      set(BUILD_FLATZINC OFF)

        # Disable all OR-Tools binaries/executables to avoid linking issues
      set(BUILD_CXX_SAMPLES OFF)
      set(BUILD_CXX_EXAMPLES OFF)
    endif()
endif()

FetchContent_Declare(
  Whisker-Analysis
  GIT_REPOSITORY https://github.com/paulmthompson/Whisker-Analysis.git
  GIT_TAG 06b5ef03a2e79c85e6ccb4c786091058eafadae2
  CMAKE_ARGS -DBUILD_WHISKERTRACKER=OFF -BUILD_TESTING=OFF
  SYSTEM
)

#add_subdirectory(Whisker-Analysis)

if (ENABLE_UI)
    FetchContent_Declare(
    qt6advanceddocking
    GIT_REPOSITORY https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System
    GIT_TAG 4.3.1
    SYSTEM
    )
    set(BUILD_EXAMPLES OFF CACHE BOOL "Disable Qt Advanced Docking examples" FORCE)
endif()

FetchContent_Declare(
  npy
  GIT_REPOSITORY https://github.com/llohse/libnpy.git
  GIT_TAG v1.0.1
  SYSTEM
)

option(ENABLE_EXECUTORCH "Build with ExecuTorch support for .pte models" OFF)

FetchContent_Declare(
    iir 
    GIT_REPOSITORY https://github.com/berndporr/iir1/
    GIT_TAG 1.9.5
    SYSTEM
)

include(pytorch_stack.cmake)
neuralyzer_declare_libtorch()

set(FETCHCONTENT_TARGETS "Whisker-Analysis" "Torch" "npy" "iir")

if (ENABLE_EXECUTORCH)
    neuralyzer_declare_executorch()
    list(APPEND FETCHCONTENT_TARGETS "executorch")
endif()

if(ENABLE_ORTOOLS)
    list(APPEND FETCHCONTENT_TARGETS "ortools")
endif()

if(ENABLE_FFMPEG)
    list(APPEND FETCHCONTENT_TARGETS "ffmpeg_wrapper")
endif()

if(ENABLE_UI)
    list(APPEND FETCHCONTENT_TARGETS "qt6advanceddocking")
endif()

# Create explicit Abseil log template instantiations for Clang 18 BEFORE building OR-Tools
if(LINUX AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    if (ENABLE_ORTOOLS OR ENABLE_FUZZ_TESTING)
        if (NOT ENABLE_ORTOOLS)
            find_package(absl REQUIRED)
        endif()

         add_library(absl_log_instantiations STATIC
            ${CMAKE_CURRENT_SOURCE_DIR}/absl_log_instantiations.cpp
        )
        target_link_libraries(absl_log_instantiations PUBLIC absl::log_internal_message)
        set_target_properties(absl_log_instantiations PROPERTIES 
            POSITION_INDEPENDENT_CODE ON
        )
        # Expose presence of the instantiation target to parent/subdirectories
        set(HAVE_ABSL_LOG_INSTANTIATIONS ON CACHE BOOL "Abseil log instantiations target is available")
        
        # Make Abseil's log_internal_message library depend on our instantiations
        # This ensures all OR-Tools binaries get the instantiations
        if(TARGET absl::log_internal_message)
            target_link_libraries(absl::log_internal_message INTERFACE absl_log_instantiations)
        endif()
    endif()
endif()

if(ENABLE_ORTOOLS)
    # Force OR-Tools to build in Release mode to avoid stack protection issues with abseil
    set(ortools_BUILD_TYPE_SAVED ${CMAKE_BUILD_TYPE})
    set(CMAKE_BUILD_TYPE Release)
    FetchContent_MakeAvailable(ortools)
    set(CMAKE_BUILD_TYPE ${ortools_BUILD_TYPE_SAVED})

    # Make available the rest of the targets
    list(REMOVE_ITEM FETCHCONTENT_TARGETS "ortools")
endif()

if(FETCHCONTENT_TARGETS)
    # Build FetchContent'd spdlog (pulled in by Whisker-Analysis) against C++20/23
    # std::format (already precompiled in whiskertoolbox_pch.hpp). This avoids both
    # vcpkg fmt 11.0.2's Clang 21 consteval bug and fmt::v11 version collisions
    # between spdlog's bundled fmt (11.1.3) and tapkee's vcpkg fmt (11.0.2).
    set(SPDLOG_FMT_EXTERNAL OFF CACHE BOOL "Use external compiled fmt for spdlog" FORCE)
    set(SPDLOG_FMT_EXTERNAL_HO OFF CACHE BOOL "Use external header-only fmt for spdlog" FORCE)
    set(SPDLOG_USE_STD_FORMAT ON CACHE BOOL "Use C++20 std::format for spdlog" FORCE)
    if(LINUX)
        # Build spdlog as a shared library on Linux so shared Whisker-Analysis
        # and downstream executables share a single spdlog instance (prevents
        # AddressSanitizer ODR violations on spdlog::spdlog_ex globals).
        set(SPDLOG_BUILD_SHARED ON CACHE BOOL "Build spdlog as a shared library" FORCE)
    endif()
    FetchContent_MakeAvailable(${FETCHCONTENT_TARGETS})
endif()

# ============================================================================
# Tapkee (header-only dimensionality reduction library)
# ============================================================================
# Tapkee's top-level CMakeLists.txt modifies global CMAKE_CXX_FLAGS and runs
# several find_package calls we don't need.  We only want the headers under
# include/, so we download with FetchContent_Populate and create our own
# INTERFACE target instead of running their build system.
FetchContent_Declare(
    tapkee
    GIT_REPOSITORY https://github.com/lisitsyn/tapkee.git
    GIT_TAG v1.3.4
    GIT_SHALLOW 1
)
FetchContent_GetProperties(tapkee)
if(NOT tapkee_POPULATED)
    FetchContent_Populate(tapkee)
endif()

find_package(Eigen3 CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)

add_library(tapkee_headers INTERFACE)
target_include_directories(tapkee_headers SYSTEM INTERFACE "${tapkee_SOURCE_DIR}/include")

#Some kind of fmt error in building with mac. linux doesn't care
if (WIN32)
  target_link_libraries(tapkee_headers INTERFACE Eigen3::Eigen fmt::fmt-header-only)
else()
  target_link_libraries(tapkee_headers INTERFACE Eigen3::Eigen fmt::fmt)
endif()

# Build without LGPL-licensed CoverTree (stay BSD-compatible)
target_compile_definitions(tapkee_headers INTERFACE GPL_FREE)
add_library(tapkee::tapkee ALIAS tapkee_headers)

# Conditionally set ffmpeg_wrapper properties if it was built
if(ENABLE_FFMPEG)
    set_target_properties(ffmpeg_wrapper PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()
set_target_properties(Whisker-Analysis PROPERTIES EXCLUDE_FROM_ALL TRUE)
# Whisker-Analysis links spdlog::spdlog_header_only privately and sets
# CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS=ON on its SHARED DLL, causing MSVC to
# compile and export inline spdlog definitions from curvature.cpp.obj that
# collide (LNK2005) with static spdlog.lib in downstream executables.
# Linking spdlog::spdlog privately defines SPDLOG_COMPILED_LIB so
# curvature.cpp.obj emits only external references (not exported in
# Whisker-Analysis.lib) and links spdlog.lib privately.
target_link_libraries(Whisker-Analysis PRIVATE spdlog::spdlog)
if(LINUX AND TARGET spdlog)
    set_target_properties(spdlog PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    )
endif()
# Workaround: Whisker-Analysis's curvature.cpp uses std::pow without #include <cmath>
# (previously pulled in transitively by spdlog's bundled fmt).
target_compile_options(Whisker-Analysis PRIVATE
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:MSVC>>:/FIcmath>
    "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<CXX_COMPILER_ID:MSVC>>>:SHELL:-include cmath>"
)

if (ENABLE_UI)
    set_target_properties(qt6advanceddocking PROPERTIES
            EXCLUDE_FROM_ALL TRUE
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
            LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
    )
endif()

set(CMAKE_PREFIX_PATH ${CMAKE_PREFIX_PATH} "${torch_SOURCE_DIR}/share/cmake/Torch" PARENT_SCOPE)
#I need to add the lib folder for ortools to be used when we find_package with ortools


#set(CMAKE_PREFIX_PATH ${CMAKE_PREFIX_PATH} "${ortools_SOURCE_DIR}/lib/cmake/ortools" PARENT_SCOPE)

set(npy_SOURCE_DIR ${npy_SOURCE_DIR} PARENT_SCOPE)
set(iir_SOURCE_DIR ${iir_SOURCE_DIR} PARENT_SCOPE)
set(ortools_SOURCE_DIR ${ortools_SOURCE_DIR} PARENT_SCOPE)

if(BUILD_TESTING)
    add_test(
        NAME verify_libtorch_download_urls
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/external/verify_libtorch_urls.cmake)
    set_tests_properties(verify_libtorch_download_urls PROPERTIES LABELS "network;external")
endif()
