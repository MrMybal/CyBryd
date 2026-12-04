# CyBryd - cmake/CyBrydTrace.cmake
# CYBRYD_TRACE: CyBryd's scopes, metrics and logs go to the application's CyInsightLib runtime (one shared library
# for the whole process, so CyBryd, CySokl, plugins and the application share one capture session).
#
# CyInsightLib comes from, in this order: a target the parent project provides (CyInsightLib::CyInsightLib), an
# installed package (find_package, CMAKE_PREFIX_PATH), or, with CYBRYD_TRACE_FETCH, FetchContent (v0.1.1; a local
# checkout with -DFETCHCONTENT_SOURCE_DIR_CYINSIGHTLIB=<dir>). The default build never resolves or downloads it.
if(NOT CYBRYD_TRACE)
    return()
endif()

if(NOT TARGET CyInsightLib::CyInsightLib)
    find_package(CyInsightLib 0.1.1 CONFIG QUIET)
endif()
if(NOT TARGET CyInsightLib::CyInsightLib)
    if(NOT CYBRYD_TRACE_FETCH)
        message(FATAL_ERROR "CYBRYD_TRACE needs a shared CyInsightLib: a parent-provided CyInsightLib::CyInsightLib "
                            "target, an installed package (CMAKE_PREFIX_PATH), or CYBRYD_TRACE_FETCH=ON.")
    endif()
    include(FetchContent)
    FetchContent_Declare(CyInsightLib
        GIT_REPOSITORY https://github.com/MrMybal/CyInsightLib.git
        GIT_TAG v0.1.1
        GIT_SUBMODULES "")
    # Function scope keeps the dependency's options out of CyBryd's.
    function(cybryd_provide_trace_runtime)
        set(BUILD_SHARED_LIBS ON)
        set(CYINSIGHTLIB_ENABLED ON)
        set(CYINSIGHTLIB_BUILD_TESTS OFF)
        set(CYINSIGHTLIB_BUILD_EXAMPLE OFF)
        set(CYINSIGHTLIB_BUILD_BENCHMARK OFF)
        set(CYINSIGHTLIB_INSTALL ${CYBRYD_INSTALL})
        FetchContent_MakeAvailable(CyInsightLib)
    endfunction()
    cybryd_provide_trace_runtime()
endif()

if(NOT TARGET CyInsightLib::Headers)
    message(FATAL_ERROR "CyInsightLib must provide CyInsightLib::Headers (0.1.1 or a compatible package).")
endif()
get_target_property(_cybryd_trace_type CyInsightLib::CyInsightLib TYPE)
if(NOT _cybryd_trace_type STREQUAL "SHARED_LIBRARY")
    message(FATAL_ERROR "CYBRYD_TRACE needs CyInsightLib as a shared library (BUILD_SHARED_LIBS=ON): one runtime, "
                        "one session for the application and every DLL or plugin.")
endif()
