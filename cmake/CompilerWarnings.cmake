# from here:
#
# https://github.com/lefticus/cppbestpractices/blob/master/02-Use_the_Tools_Available.md

if("${CLANG_OPTIONS}" STREQUAL "")
    set(CLANG_OPTIONS
            -Wall
            -Wextra # reasonable and standard
            -Wshadow # warn the user if a variable declaration shadows one from a parent context
            -Wnon-virtual-dtor # warn the user if a class with virtual functions has a non-virtual destructor. This helps
            # catch hard to track down memory errors
            -Wold-style-cast # warn for c-style casts
            -Wcast-align # warn for potential performance problem casts
            -Wunused # warn on anything being unused
            -Woverloaded-virtual # warn if you overload (not override) a virtual function
            -Wpedantic # warn if non-standard C++ is used
            -Wconversion # warn on type conversions that may lose data
            -Wsign-conversion # warn on sign conversions
            -Wnull-dereference # warn if a null dereference is detected
            -Wdouble-promotion # warn if float is implicit promoted to double
            -Wformat=2 # warn on security issues around functions that format output (ie printf)
            -Wimplicit-fallthrough # warn on statements that fallthrough without an explicit annotation
            -fPIC
    )

    if(ENABLE_OPTIMIZATION_REPORTS)
        list(APPEND CLANG_OPTIONS 
        -Rpass=loop-vectorize 
        -Rpass-missed=loop-vectorize 
        -Rpass-analysis=loop-vectorize
        -fsave-optimization-record
        )
        message(STATUS "Clang optimization reports: ENABLED (use -Rpass, -Rpass-missed, and -Rpass-analysis)")
    endif()
    
    if(ENABLE_TIME_TRACE)
        list(APPEND CLANG_OPTIONS -ftime-trace)
        message(STATUS "Clang time trace: ENABLED (use -ftime-trace)")
    endif()
endif()

if("${MSVC_WARNINGS}" STREQUAL "")
    set(MSVC_WARNINGS
        /W4 # Baseline reasonable warnings
        /w14242 # 'identifier': conversion from 'type1' to 'type2', possible loss of data
        /w14254 # 'operator': conversion from 'type1:field_bits' to 'type2:field_bits', possible loss of data
        /w14263 # 'function': member function does not override any base class virtual member function
        /w14265 # 'classname': class has virtual functions, but destructor is not virtual instances of this class may not
                # be destructed correctly
        /w14287 # 'operator': unsigned/negative constant mismatch
        /we4289 # nonstandard extension used: 'variable': loop control variable declared in the for-loop is used outside
                # the for-loop scope
        /w14296 # 'operator': expression is always 'boolean_value'
        /w14311 # 'variable': pointer truncation from 'type1' to 'type2'
        /w14545 # expression before comma evaluates to a function which is missing an argument list
        /w14546 # function call before comma missing argument list
        /w14547 # 'operator': operator before comma has no effect; expected operator with side-effect
        /w14549 # 'operator': operator before comma has no effect; did you intend 'operator'?
        /w14555 # expression has no effect; expected expression with side- effect
        /w14619 # pragma warning: there is no warning number 'number'
        /w14640 # Enable warning on thread un-safe static member initialization
        /w14826 # Conversion from 'type1' to 'type2' is sign-extended. This may cause unexpected runtime behavior.
        /w14905 # wide string literal cast to 'LPSTR'
        /w14906 # string literal cast to 'LPWSTR'
        /w14928 # illegal copy-initialization; more than one user-defined conversion has been implicitly applied
        /permissive- # standards conformance mode for MSVC compiler.
        /openmp:llvm
        /Zc:__cplusplus # Report correct C++ standard version in __cplusplus macro
        /utf-8 # Set source and execution character set to UTF-8

    )
  endif()

option(ENABLE_MSVC_ANALYZE "Enable MSVC static code analysis (/analyze + EspXEngine)" OFF)
set(MSVC_ANALYZE_MAX_PATHS "1024" CACHE STRING "Maximum control-flow paths per function for MSVC /analyze:max_paths")
set(MSVC_ANALYZE_RULESET "${CMAKE_SOURCE_DIR}/tools/static_analysis/msvc/deep.ruleset" CACHE FILEPATH "Path to MSVC .ruleset XML file for /analyze:ruleset")

if(MSVC AND ENABLE_MSVC_ANALYZE)
    set(MSVC_ANALYZE_OPTIONS
        $<$<COMPILE_LANGUAGE:CXX>:/analyze>
        $<$<COMPILE_LANGUAGE:CXX>:/analyze:WX->
        $<$<COMPILE_LANGUAGE:CXX>:/analyze:external->
        $<$<COMPILE_LANGUAGE:CXX>:/analyze:max_paths${MSVC_ANALYZE_MAX_PATHS}>
        $<$<COMPILE_LANGUAGE:CXX>:/analyze:log:format:sarif>
        $<$<COMPILE_LANGUAGE:CXX>:/analyze:autolog:ext.sarif>
        "$<$<COMPILE_LANGUAGE:CXX>:SHELL:/analyze:plugin EspXEngine.dll>"
        "$<$<COMPILE_LANGUAGE:CXX>:SHELL:/external:I \"${CMAKE_BINARY_DIR}/_deps\">"
        $<$<COMPILE_LANGUAGE:CXX>:/external:W0>
    )
    if(MSVC_ANALYZE_RULESET AND EXISTS "${MSVC_ANALYZE_RULESET}")
        list(APPEND MSVC_ANALYZE_OPTIONS
            "$<$<COMPILE_LANGUAGE:CXX>:SHELL:/analyze:ruleset \"${MSVC_ANALYZE_RULESET}\">"
        )
        message(STATUS "MSVC static analysis: ENABLED (ruleset: ${MSVC_ANALYZE_RULESET}, max_paths: ${MSVC_ANALYZE_MAX_PATHS})")
    else()
        message(WARNING "MSVC static analysis: ENABLED, but ruleset not found at '${MSVC_ANALYZE_RULESET}'; falling back to MSVC defaults")
    endif()
endif()

# Applies MSVC static analysis options PRIVATE to a compiled target.
# Kept separate from MSVC_WARNINGS so INTERFACE_LIBRARY targets never propagate
# /analyze:plugin EspXEngine.dll twice (which triggers fatal error C1260).
function(apply_msvc_analyze_options target_name)
    if(MSVC AND ENABLE_MSVC_ANALYZE AND MSVC_ANALYZE_OPTIONS)
        target_compile_options(${target_name} PRIVATE ${MSVC_ANALYZE_OPTIONS})
    endif()
endfunction()

  if("${GCC_WARNINGS}" STREQUAL "")
     set(GCC_WARNINGS
         -Wall
         -Wextra # reasonable and standard
         -Wshadow # warn the user if a variable declaration shadows one from a parent context
         -Wnon-virtual-dtor # warn the user if a class with virtual functions has a non-virtual destructor. This helps
         # catch hard to track down memory errors
         -Wold-style-cast # warn for c-style casts
         -Wcast-align # warn for potential performance problem casts
         -Wunused # warn on anything being unused
         -Woverloaded-virtual # warn if you overload (not override) a virtual function
         -Wpedantic # warn if non-standard C++ is used
         -Wconversion # warn on type conversions that may lose data
         -Wsign-conversion # warn on sign conversions
         -Wnull-dereference # warn if a null dereference is detected
         -Wdouble-promotion # warn if float is implicit promoted to double
         -Wformat=2 # warn on security issues around functions that format output (ie printf)
         -Wimplicit-fallthrough # warn on statements that fallthrough without an explicit annotation
         -Wmisleading-indentation # warn if indentation implies blocks where blocks do not exist
         -Wduplicated-cond # warn if if / else chain has duplicated conditions
         -Wduplicated-branches # warn if if / else branches have duplicated code
         -Wlogical-op # warn about logical operations being used where bitwise were probably wanted
         -Wuseless-cast # warn if you perform a cast to the same type
         -Wsuggest-override # warn if an overridden member function is not marked 'override' or 'final'
         -Wuninitialized
         -fPIC
     )
   endif()

include(GenerateExportHeader)

function(set_target_compiler_warnings target_name)

  set(options MANUAL_EXPORT)
  set(oneValueArgs EXPORT_FILE_NAME EXPORT_MACRO_NAME)
  set(multiValueArgs)
  cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

  get_target_property(target_type ${target_name} TYPE)

  if(target_type STREQUAL "INTERFACE_LIBRARY")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
      target_compile_options(${target_name} INTERFACE ${CLANG_OPTIONS})
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      target_compile_options(${target_name} INTERFACE ${GCC_WARNINGS})
    elseif(MSVC)
      target_compile_options(${target_name} INTERFACE ${MSVC_WARNINGS})
    endif()
    return()
  else()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
      target_compile_options(${target_name} PRIVATE ${CLANG_OPTIONS})
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      target_compile_options(${target_name} PRIVATE ${GCC_WARNINGS})
    elseif(MSVC)
      target_compile_options(${target_name} PRIVATE ${MSVC_WARNINGS})
      apply_msvc_analyze_options(${target_name})
    endif()
  endif()

  if(ARG_MANUAL_EXPORT)
    # Only library targets (SHARED, STATIC, MODULE) generate export headers
    if(target_type MATCHES "^(SHARED_LIBRARY|STATIC_LIBRARY|MODULE_LIBRARY)$")
      # Set hidden visibility on GCC/Clang and disable Windows auto-export
      set_target_properties(${target_name} PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        WINDOWS_EXPORT_ALL_SYMBOLS OFF
      )

      # Determine export header filename (default: <lowercase_target>_export.h)
      if(ARG_EXPORT_FILE_NAME)
        set(export_header_rel "${ARG_EXPORT_FILE_NAME}")
      else()
        string(TOLOWER "${target_name}" target_lower)
        set(export_header_rel "${target_lower}_export.h")
      endif()
      set(export_header_full "${CMAKE_CURRENT_BINARY_DIR}/${export_header_rel}")

      # Build generate_export_header arguments
      set(gen_export_args ${target_name} EXPORT_FILE_NAME "${export_header_full}")
      if(ARG_EXPORT_MACRO_NAME)
        list(APPEND gen_export_args EXPORT_MACRO_NAME "${ARG_EXPORT_MACRO_NAME}")
      endif()

      generate_export_header(${gen_export_args})

      target_include_directories(${target_name} PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>"
      )
    endif()
  else()
    # Default behavior: keep Windows auto-export enabled for shared libraries/DLLs
    if(target_type MATCHES "^(SHARED_LIBRARY|MODULE_LIBRARY)$")
      set_target_properties(${target_name} PROPERTIES
        WINDOWS_EXPORT_ALL_SYMBOLS ON
      )
    endif()
  endif()
endfunction()
