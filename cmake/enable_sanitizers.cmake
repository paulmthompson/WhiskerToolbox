option(enableAddressSanitizer "Enable AddressSanitizer instrumentation" OFF)
option(ENABLE_FUZZ_COVERAGE "Instrument src/ libraries with SanitizerCoverage for deep --fuzz continuous fuzzing (Clang + ASan only)" OFF)

set(WHISKERTOOLBOX_FUZZ_COVERAGE_ACTIVE FALSE)
if (ENABLE_FUZZ_COVERAGE)
    if (UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        if (NOT enableAddressSanitizer)
            message(WARNING "ENABLE_FUZZ_COVERAGE=ON requires enableAddressSanitizer=ON so non-fuzz binaries resolve __sanitizer_cov_* stubs; ignoring ENABLE_FUZZ_COVERAGE.")
        else()
            message(STATUS "Enabling SanitizerCoverage (inline-8bit-counters, trace-cmp) across non-shared project targets for deep FuzzTest coverage")
            set(WHISKERTOOLBOX_FUZZ_COVERAGE_ACTIVE TRUE)
            # Google FuzzTest records SanitizerCoverage metrics only for the first DSO
            # that calls __sanitizer_cov_8bit_counters_init. Dynamic linker (.init_array)
            # constructors for SHARED libraries (e.g. libspdlog.so, libqt6advanceddocking.so,
            # libStateEstimation.so) execute before main(), so instrumenting external or
            # SHARED DSOs hijacks FuzzTest's counter map away from the main executable.
            # Scope instrumentation to first-party STATIC/OBJECT/EXECUTABLE targets under
            # src/, tests/, and benchmark/ (matching all shared REUSE_FROM PCH donor hosts).
            set(_wt_fuzz_cov_cond
                "$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<NOT:$<STREQUAL:$<TARGET_PROPERTY:TYPE>,SHARED_LIBRARY>>,$<NOT:$<STREQUAL:$<TARGET_PROPERTY:TYPE>,MODULE_LIBRARY>>,$<OR:$<PATH:IS_PREFIX,NORMALIZE,${CMAKE_SOURCE_DIR}/src,$<TARGET_PROPERTY:SOURCE_DIR>>,$<PATH:IS_PREFIX,NORMALIZE,${CMAKE_SOURCE_DIR}/tests,$<TARGET_PROPERTY:SOURCE_DIR>>,$<PATH:IS_PREFIX,NORMALIZE,${CMAKE_SOURCE_DIR}/benchmark,$<TARGET_PROPERTY:SOURCE_DIR>>>>"
            )
            add_compile_options(
                "$<${_wt_fuzz_cov_cond}:-fsanitize-coverage=inline-8bit-counters>"
                "$<${_wt_fuzz_cov_cond}:-fsanitize-coverage=trace-cmp>"
            )
        endif()
    else()
        message(WARNING "ENABLE_FUZZ_COVERAGE is only supported with Clang on Unix; ignoring.")
    endif()
endif()

if (enableAddressSanitizer)
    if (WIN32 AND MSVC)
        message(STATUS "Enabling AddressSanitizer for MSVC (Debug, Release, RelWithDebInfo)")
        foreach(_cfg DEBUG RELEASE RELWITHDEBINFO)
            set(CMAKE_CXX_FLAGS_${_cfg} "${CMAKE_CXX_FLAGS_${_cfg}} /fsanitize=address")
            set(CMAKE_C_FLAGS_${_cfg} "${CMAKE_C_FLAGS_${_cfg}} /fsanitize=address")
        endforeach()
        # Non-instrumented third-party STL binaries (Qt, vcpkg) require container/string
        # annotations to be disabled on MSVC to prevent ODR / annotation mismatch errors.
        add_compile_definitions(_DISABLE_STRING_ANNOTATION=1 _DISABLE_VECTOR_ANNOTATION=1)
        # Append /INCREMENTAL:NO to per-config linker flags so it overrides CMake's
        # default /INCREMENTAL in Debug and RelWithDebInfo.
        foreach(_cfg DEBUG RELWITHDEBINFO)
            set(CMAKE_EXE_LINKER_FLAGS_${_cfg} "${CMAKE_EXE_LINKER_FLAGS_${_cfg}} /INCREMENTAL:NO")
            set(CMAKE_SHARED_LINKER_FLAGS_${_cfg} "${CMAKE_SHARED_LINKER_FLAGS_${_cfg}} /INCREMENTAL:NO")
            set(CMAKE_MODULE_LINKER_FLAGS_${_cfg} "${CMAKE_MODULE_LINKER_FLAGS_${_cfg}} /INCREMENTAL:NO")
        endforeach()
    endif()

    if (UNIX)
        if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            message(STATUS "Enabling AddressSanitizer for Clang (Debug, Release, RelWithDebInfo)")
            set(SANITIZER_FLAGS_ASAN "-fsanitize=address -fno-omit-frame-pointer")
            set(SANITIZER_LINK_FLAGS_ASAN "-fsanitize=address")

            if (NOT APPLE)
                # Enable libstdc++ bounds/precondition assertions even in optimized (-O2)
                # sanitizer builds where __OPTIMIZE__ suppresses default STL assertions.
                add_compile_definitions(_GLIBCXX_ASSERTIONS)
            endif()

            foreach(_cfg DEBUG RELEASE RELWITHDEBINFO)
                set(CMAKE_CXX_FLAGS_${_cfg} "${CMAKE_CXX_FLAGS_${_cfg}} ${SANITIZER_FLAGS_ASAN}")
                set(CMAKE_C_FLAGS_${_cfg} "${CMAKE_C_FLAGS_${_cfg}} ${SANITIZER_FLAGS_ASAN}")
            endforeach()

            set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${SANITIZER_LINK_FLAGS_ASAN}")
            set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} ${SANITIZER_LINK_FLAGS_ASAN}")
            set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} ${SANITIZER_LINK_FLAGS_ASAN}")

            # UBSan only in Debug to avoid issues with prebuilt dependencies
            message(STATUS "Enabling UndefinedBehaviorSanitizer for Clang (Debug only)")
            set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -fsanitize=undefined")
            set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -fsanitize=undefined")
            set(CMAKE_EXE_LINKER_FLAGS_DEBUG "${CMAKE_EXE_LINKER_FLAGS_DEBUG} -fsanitize=undefined")
            set(CMAKE_SHARED_LINKER_FLAGS_DEBUG "${CMAKE_SHARED_LINKER_FLAGS_DEBUG} -fsanitize=undefined")
            set(CMAKE_MODULE_LINKER_FLAGS_DEBUG "${CMAKE_MODULE_LINKER_FLAGS_DEBUG} -fsanitize=undefined")

        elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            message(STATUS "Enabling AddressSanitizer for GCC (Debug, Release, RelWithDebInfo)")
            # -fno-stack-protector: ASan's stack instrumentation conflicts with GCC's
            # built-in stack protector canaries, causing spurious "stack smashing detected"
            # crashes (especially when linking large non-instrumented libraries like OR-Tools).
            # ASan already provides superior stack buffer overflow detection, making
            # -fstack-protector redundant.
            set(SANITIZER_FLAGS_ASAN "-fsanitize=address -fno-omit-frame-pointer -fPIC -fno-stack-protector")
            set(SANITIZER_LINK_FLAGS_ASAN "-fsanitize=address")

            # Enable libstdc++ bounds/precondition assertions across all sanitizer build types
            # (libstdc++ only enables them by default when __OPTIMIZE__ is not defined).
            add_compile_definitions(_GLIBCXX_ASSERTIONS)

            foreach(_cfg DEBUG RELEASE RELWITHDEBINFO)
                set(CMAKE_CXX_FLAGS_${_cfg} "${CMAKE_CXX_FLAGS_${_cfg}} ${SANITIZER_FLAGS_ASAN}")
                set(CMAKE_C_FLAGS_${_cfg} "${CMAKE_C_FLAGS_${_cfg}} ${SANITIZER_FLAGS_ASAN}")
            endforeach()

            set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${SANITIZER_LINK_FLAGS_ASAN}")
            set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} ${SANITIZER_LINK_FLAGS_ASAN}")
            set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} ${SANITIZER_LINK_FLAGS_ASAN}")

            # UBSan only in Debug to avoid issues with prebuilt dependencies
            message(STATUS "Enabling UndefinedBehaviorSanitizer for GCC (Debug only)")
            set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -fsanitize=undefined")
            set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -fsanitize=undefined")
            set(CMAKE_EXE_LINKER_FLAGS_DEBUG "${CMAKE_EXE_LINKER_FLAGS_DEBUG} -fsanitize=undefined")
            set(CMAKE_SHARED_LINKER_FLAGS_DEBUG "${CMAKE_SHARED_LINKER_FLAGS_DEBUG} -fsanitize=undefined")
            set(CMAKE_MODULE_LINKER_FLAGS_DEBUG "${CMAKE_MODULE_LINKER_FLAGS_DEBUG} -fsanitize=undefined")
        endif()
    endif()
endif()
