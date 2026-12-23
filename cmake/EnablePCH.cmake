#[[
EnablePCH.cmake — Precompiled header support for WhiskerToolbox

Provides eight functions:

  Per-target PCH (default — each target compiles its own PCH):
    enable_whiskertoolbox_pch(<target>)
    enable_whiskertoolbox_qt_pch(<target>)
    enable_whiskertoolbox_test_pch(<target>)
    enable_whiskertoolbox_qt_test_pch(<target>)

  Shared PCH (opt-in — many targets reuse a single compiled PCH):
    enable_whiskertoolbox_shared_pch(<target>)
    enable_whiskertoolbox_shared_qt_pch(<target>)
    enable_whiskertoolbox_shared_test_pch(<target>)
    enable_whiskertoolbox_shared_qt_test_pch(<target>)

The shared variants use CMake's REUSE_FROM mechanism: the PCH is compiled
once on a small host target, and every consumer target reuses that binary.
This dramatically reduces build times when many static libraries all include
the same standard-library / Catch2 headers.

Requirements for REUSE_FROM (CMake ≥ 3.16):
  • Same CXX_STANDARD (all targets use C++23 here).
  • Compatible compiler options — warning flags are fine; ABI-changing flags
    are not.  Targets that add non-standard compile options or definitions
    that affect standard-library parsing should stick to per-target PCH.
  • Include directories do NOT need to match.  Only the host target needs
    the include paths required to compile the PCH header (standard library
    headers are found automatically).

To disable all PCH:          cmake -DDISABLE_PCH=ON ...
To force per-target PCH only: cmake -DDISABLE_SHARED_PCH=ON ...
]]

option(DISABLE_PCH        "Disable precompiled headers entirely"       OFF)
option(DISABLE_SHARED_PCH "Force per-target PCH (disable REUSE_FROM)" OFF)

# ── Internal: guard checks shared by all four public functions ────────
macro(_whiskertoolbox_pch_guard target result_var)
    set(${result_var} FALSE)
    if(DISABLE_PCH)
        set(${result_var} TRUE)
    elseif(NOT TARGET ${target})
        message(WARNING "PCH: target '${target}' does not exist, skipping")
        set(${result_var} TRUE)
    elseif(WIN32)
        get_target_property(_pch_tt ${target} TYPE)
        if(_pch_tt STREQUAL "SHARED_LIBRARY")
            set(${result_var} TRUE)
        endif()
    endif()
endmacro()

# ── Internal: ensure consumer matches host's -fPIC on Clang/GCC ──────
#  PCH hosts are compiled with CLANG_OPTIONS / GCC_WARNINGS (which include
#  -fPIC). Executables that omit set_target_compiler_warnings() and don't link
#  Qt6 default to -fPIE on Linux, causing Clang's "is pie differs" PCH error.
macro(_whiskertoolbox_ensure_shared_pch_pic target)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(${target} PRIVATE -fPIC)
    endif()
endmacro()

# ── Internal: create the main PCH host (called once, lazily) ─────────
macro(_whiskertoolbox_ensure_pch_host)
    if(NOT TARGET _whiskertoolbox_pch_host)
        set(_pch_host_src "${CMAKE_BINARY_DIR}/_pch_host.cpp")
        if(NOT EXISTS "${_pch_host_src}")
            file(WRITE "${_pch_host_src}" "// PCH host translation unit — do not edit\n")
        endif()

        add_library(_whiskertoolbox_pch_host STATIC "${_pch_host_src}")

        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            target_compile_options(_whiskertoolbox_pch_host PRIVATE ${CLANG_OPTIONS} ${CLANG_WARNING_FLOOR})
        elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(_whiskertoolbox_pch_host PRIVATE ${GCC_WARNINGS} ${GCC_WARNING_FLOOR})
        elseif(MSVC)
            target_compile_options(_whiskertoolbox_pch_host PRIVATE ${MSVC_WARNINGS} ${MSVC_WARNING_FLOOR})
            apply_msvc_analyze_options(_whiskertoolbox_pch_host)
        endif()

        target_precompile_headers(_whiskertoolbox_pch_host PRIVATE
            ${CMAKE_SOURCE_DIR}/src/whiskertoolbox_pch.hpp
        )
    endif()
endmacro()

# ── Internal: create the Qt PCH host (called once, lazily) ───────────
#  Deferred because find_package(Qt6 ...) runs in src/WhiskerToolbox/CMakeLists.txt,
#  after this file is include()'d from the root.
macro(_whiskertoolbox_ensure_qt_pch_host)
    if(NOT TARGET _whiskertoolbox_qt_pch_host)
        set(_qt_pch_host_src "${CMAKE_BINARY_DIR}/_pch_qt_host.cpp")
        if(NOT EXISTS "${_qt_pch_host_src}")
            file(WRITE "${_qt_pch_host_src}" "// Qt PCH host translation unit — do not edit\n")
        endif()

        add_library(_whiskertoolbox_qt_pch_host STATIC "${_qt_pch_host_src}")

        set_target_properties(_whiskertoolbox_qt_pch_host PROPERTIES
            AUTOMOC OFF
            AUTOUIC OFF
            AUTORCC OFF
        )

        # Qt6::Widgets transitively provides Qt6::Core and Qt6::Gui include paths
        # and matching QT_CORE_LIB / QT_GUI_LIB / QT_WIDGETS_LIB / QT_NO_DEBUG defs.
        target_link_libraries(_whiskertoolbox_qt_pch_host PRIVATE Qt6::Widgets)

        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            target_compile_options(_whiskertoolbox_qt_pch_host PRIVATE ${CLANG_OPTIONS} ${CLANG_WARNING_FLOOR})
        elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(_whiskertoolbox_qt_pch_host PRIVATE ${GCC_WARNINGS} ${GCC_WARNING_FLOOR})
        elseif(MSVC)
            target_compile_options(_whiskertoolbox_qt_pch_host PRIVATE ${MSVC_WARNINGS} ${MSVC_WARNING_FLOOR})
            apply_msvc_analyze_options(_whiskertoolbox_qt_pch_host)
        endif()

        target_precompile_headers(_whiskertoolbox_qt_pch_host PRIVATE
            ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/whiskertoolbox_qt_pch.hpp
        )
    endif()
endmacro()

# ── Internal: create the test PCH host (called once, lazily) ─────────
#  Deferred because Catch2 is fetched in tests/CMakeLists.txt, which runs
#  after this file is include()'d from the root.
macro(_whiskertoolbox_ensure_test_pch_host)
    if(NOT TARGET _whiskertoolbox_test_pch_host)
        set(_test_pch_host_src "${CMAKE_BINARY_DIR}/_pch_test_host.cpp")
        if(NOT EXISTS "${_test_pch_host_src}")
            file(WRITE "${_test_pch_host_src}" "// Test PCH host translation unit — do not edit\n")
        endif()

        add_library(_whiskertoolbox_test_pch_host STATIC "${_test_pch_host_src}")

        # Catch2 must already be available (FetchContent_MakeAvailable in tests/)
        target_link_libraries(_whiskertoolbox_test_pch_host PRIVATE Catch2::Catch2)

        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            target_compile_options(_whiskertoolbox_test_pch_host PRIVATE ${CLANG_OPTIONS} ${CLANG_WARNING_FLOOR})
        elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(_whiskertoolbox_test_pch_host PRIVATE ${GCC_WARNINGS} ${GCC_WARNING_FLOOR})
        elseif(MSVC)
            target_compile_options(_whiskertoolbox_test_pch_host PRIVATE ${MSVC_WARNINGS} ${MSVC_WARNING_FLOOR})
            apply_msvc_analyze_options(_whiskertoolbox_test_pch_host)
        endif()

        target_precompile_headers(_whiskertoolbox_test_pch_host PRIVATE
            ${CMAKE_SOURCE_DIR}/tests/whiskertoolbox_test_pch.hpp
        )
    endif()
endmacro()

# ── Internal: create the Qt test PCH host (called once, lazily) ──────
#  Deferred because both Qt6::Widgets and Catch2::Catch2 are loaded in
#  subdirectories after this file is include()'d from the root.
macro(_whiskertoolbox_ensure_qt_test_pch_host)
    if(NOT TARGET _whiskertoolbox_qt_test_pch_host)
        set(_qt_test_pch_host_src "${CMAKE_BINARY_DIR}/_pch_qt_test_host.cpp")
        if(NOT EXISTS "${_qt_test_pch_host_src}")
            file(WRITE "${_qt_test_pch_host_src}" "// Qt Test PCH host translation unit — do not edit\n")
        endif()

        add_library(_whiskertoolbox_qt_test_pch_host STATIC "${_qt_test_pch_host_src}")

        set_target_properties(_whiskertoolbox_qt_test_pch_host PROPERTIES
            AUTOMOC OFF
            AUTOUIC OFF
            AUTORCC OFF
        )

        target_link_libraries(_whiskertoolbox_qt_test_pch_host PRIVATE Qt6::Widgets Catch2::Catch2)

        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            target_compile_options(_whiskertoolbox_qt_test_pch_host PRIVATE ${CLANG_OPTIONS} ${CLANG_WARNING_FLOOR})
        elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(_whiskertoolbox_qt_test_pch_host PRIVATE ${GCC_WARNINGS} ${GCC_WARNING_FLOOR})
        elseif(MSVC)
            target_compile_options(_whiskertoolbox_qt_test_pch_host PRIVATE ${MSVC_WARNINGS} ${MSVC_WARNING_FLOOR})
            apply_msvc_analyze_options(_whiskertoolbox_qt_test_pch_host)
        endif()

        target_precompile_headers(_whiskertoolbox_qt_test_pch_host PRIVATE
            ${CMAKE_SOURCE_DIR}/tests/whiskertoolbox_qt_test_pch.hpp
        )
    endif()
endmacro()

# ══════════════════════════════════════════════════════════════════════
# Public API
# ══════════════════════════════════════════════════════════════════════

#[[
enable_whiskertoolbox_pch(<target>)

Attach a per-target PCH.  Each target compiles its own copy.
Use this for targets with non-standard compile options.
]]
function(enable_whiskertoolbox_pch target)
    _whiskertoolbox_pch_guard(${target} _skip)
    if(_skip)
        return()
    endif()

    target_precompile_headers(${target}
        PRIVATE
            ${CMAKE_SOURCE_DIR}/src/whiskertoolbox_pch.hpp
    )
endfunction()

#[[
enable_whiskertoolbox_qt_pch(<target>)

Per-target Qt PCH (includes STL + Qt6 Core/Gui/Widgets headers).
Use this for Qt targets with non-standard compile options.
]]
function(enable_whiskertoolbox_qt_pch target)
    _whiskertoolbox_pch_guard(${target} _skip)
    if(_skip)
        return()
    endif()

    target_precompile_headers(${target}
        PRIVATE
            ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/whiskertoolbox_qt_pch.hpp
    )
endfunction()

#[[
enable_whiskertoolbox_test_pch(<target>)

Per-target test PCH (includes Catch2 headers).
Use this for test targets with non-standard compile options.
]]
function(enable_whiskertoolbox_test_pch target)
    _whiskertoolbox_pch_guard(${target} _skip)
    if(_skip)
        return()
    endif()

    target_precompile_headers(${target}
        PRIVATE
            ${CMAKE_SOURCE_DIR}/tests/whiskertoolbox_test_pch.hpp
    )
endfunction()

#[[
enable_whiskertoolbox_qt_test_pch(<target>)

Per-target Qt test PCH (includes STL + Qt6 Core/Gui/Widgets + Catch2 headers).
Use this for Qt test targets with non-standard compile options.
]]
function(enable_whiskertoolbox_qt_test_pch target)
    _whiskertoolbox_pch_guard(${target} _skip)
    if(_skip)
        return()
    endif()

    target_precompile_headers(${target}
        PRIVATE
            ${CMAKE_SOURCE_DIR}/tests/whiskertoolbox_qt_test_pch.hpp
    )
endfunction()

#[[
enable_whiskertoolbox_shared_pch(<target>)

Reuse a single compiled PCH across many targets.  Falls back to per-target
PCH if DISABLE_SHARED_PCH is ON.

Only use this for targets whose compile options are compatible with the
standard project warnings (CLANG_OPTIONS / GCC_WARNINGS / MSVC_WARNINGS).
Targets that add extra flags affecting ABI or standard-library parsing
should use enable_whiskertoolbox_pch() instead.
]]
function(enable_whiskertoolbox_shared_pch target)
    _whiskertoolbox_pch_guard(${target} _skip)
    if(_skip)
        return()
    endif()

    if(DISABLE_SHARED_PCH)
        # Fall back to per-target PCH
        target_precompile_headers(${target}
            PRIVATE
                ${CMAKE_SOURCE_DIR}/src/whiskertoolbox_pch.hpp
        )
        return()
    endif()

    _whiskertoolbox_ensure_pch_host()
    _whiskertoolbox_ensure_shared_pch_pic(${target})
    target_precompile_headers(${target} REUSE_FROM _whiskertoolbox_pch_host)
endfunction()

#[[
enable_whiskertoolbox_shared_qt_pch(<target>)

Shared Qt PCH (includes STL + Qt6 Core/Gui/Widgets headers).  Falls back to
per-target Qt PCH if DISABLE_SHARED_PCH is ON.

Requires that Qt6::Widgets has been found and that the target links Qt6::Widgets
(directly or transitively) without incompatible compile options or pre-Qt
Python.h/LibTorch includes that conflict with Qt's `slots` macro.
]]
function(enable_whiskertoolbox_shared_qt_pch target)
    _whiskertoolbox_pch_guard(${target} _skip)
    if(_skip)
        return()
    endif()

    if(DISABLE_SHARED_PCH)
        target_precompile_headers(${target}
            PRIVATE
                ${CMAKE_SOURCE_DIR}/src/WhiskerToolbox/whiskertoolbox_qt_pch.hpp
        )
        return()
    endif()

    _whiskertoolbox_ensure_qt_pch_host()
    _whiskertoolbox_ensure_shared_pch_pic(${target})
    target_precompile_headers(${target} REUSE_FROM _whiskertoolbox_qt_pch_host)
endfunction()

#[[
enable_whiskertoolbox_shared_test_pch(<target>)

Shared test PCH (includes Catch2 headers).  Falls back to per-target PCH
if DISABLE_SHARED_PCH is ON.
]]
function(enable_whiskertoolbox_shared_test_pch target)
    _whiskertoolbox_pch_guard(${target} _skip)
    if(_skip)
        return()
    endif()

    if(DISABLE_SHARED_PCH)
        target_precompile_headers(${target}
            PRIVATE
                ${CMAKE_SOURCE_DIR}/tests/whiskertoolbox_test_pch.hpp
        )
        return()
    endif()

    _whiskertoolbox_ensure_test_pch_host()
    _whiskertoolbox_ensure_shared_pch_pic(${target})
    target_precompile_headers(${target} REUSE_FROM _whiskertoolbox_test_pch_host)
endfunction()

#[[
enable_whiskertoolbox_shared_qt_test_pch(<target>)

Shared Qt test PCH (includes STL + Qt6 Core/Gui/Widgets + Catch2 headers).
Falls back to per-target Qt test PCH if DISABLE_SHARED_PCH is ON.

Do NOT use on test targets whose translation units include LibTorch/ATen or
pybind11/Python.h headers before Qt (use enable_whiskertoolbox_shared_test_pch
instead to avoid Qt's `slots` macro conflict).
]]
function(enable_whiskertoolbox_shared_qt_test_pch target)
    _whiskertoolbox_pch_guard(${target} _skip)
    if(_skip)
        return()
    endif()

    if(DISABLE_SHARED_PCH)
        target_precompile_headers(${target}
            PRIVATE
                ${CMAKE_SOURCE_DIR}/tests/whiskertoolbox_qt_test_pch.hpp
        )
        return()
    endif()

    _whiskertoolbox_ensure_qt_test_pch_host()
    _whiskertoolbox_ensure_shared_pch_pic(${target})
    target_precompile_headers(${target} REUSE_FROM _whiskertoolbox_qt_test_pch_host)
endfunction()
