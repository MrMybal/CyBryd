cmake_minimum_required(VERSION 3.24)

# Single source of truth for the version: include/cybryd/core/Version.h
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/cybryd/core/Version.h" _cybryd_version_lines
     REGEX "^#define CYBRYD_VERSION_(MAJOR|MINOR|PATCH) [0-9]+$")
foreach(_line IN LISTS _cybryd_version_lines)
    if(_line MATCHES "^#define CYBRYD_VERSION_(MAJOR|MINOR|PATCH) ([0-9]+)$")
        set(_cybryd_version_${CMAKE_MATCH_1} ${CMAKE_MATCH_2})
    endif()
endforeach()

project(CyBryd
    VERSION ${_cybryd_version_MAJOR}.${_cybryd_version_MINOR}.${_cybryd_version_PATCH}
    DESCRIPTION "Modular multi-language scripting layer of Cyngine, built on the CySigyr reflection"
    HOMEPAGE_URL "https://github.com/MrMybal/CyBryd"
    LANGUAGES C CXX
)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
# Languages (phase P1 and later). Declared now so presets and scripts stay stable; a runtime that is not
# implemented yet refuses to configure instead of silently doing nothing.
option(CYBRYD_WITH_LUAU "Luau runtime (third_party/luau)" ON)
option(CYBRYD_WITH_ANGELSCRIPT "AngelScript runtime (third_party/angelscript)" ON)
option(CYBRYD_WITH_WASM "Wasm runtime (engines: WAMR, Wasm3, Wasmtime)" OFF)
option(CYBRYD_WITH_CSHARP "C# runtime (CoreCLR on desktop, Mono on Android; building needs the .NET 8 SDK)" OFF)
option(CYBRYD_WITH_LUAJIT "LuaJIT runtime (third_party/luajit; x64 and arm64)" OFF)
option(CYBRYD_WITH_PYTHON "CPython runtime (editor and tools only; links the CPython 3.10+ of the machine)" OFF)
option(CYBRYD_WITH_GRAPH "Nodal graph core and the 'nodal' runtime" ON)
option(CYBRYD_WITH_INTEROP "Direct calls between scripts of any runtime (exports the host publishes; values and object handles only)" OFF)
option(CYBRYD_WITH_DEBUG "Debug Adapter Protocol server (editor)" OFF)
option(CYBRYD_TRACE "Instrument CyBryd with the application's shared CyInsightLib runtime" OFF)
option(CYBRYD_TRACE_FETCH "With CYBRYD_TRACE: fetch CyInsightLib when no package or target provides it" OFF)

option(CYBRYD_BUILD_CONFORMANCE "Build the runtime conformance suite (CyBryd::Conformance)" ON)
option(CYBRYD_BUILD_TESTS "Build CyBryd tests" OFF)
option(CYBRYD_BUILD_EXAMPLES "Build CyBryd examples" OFF)
option(CYBRYD_BUILD_TOOLS "Build the cybrydc command-line tool" ON)
option(CYBRYD_SANITIZE_ADDRESS "Build with AddressSanitizer (+ UBSan where supported)" OFF)
option(CYBRYD_WARNINGS_AS_ERRORS "Treat compiler warnings as errors for CyBryd targets" OFF)
option(CYBRYD_BUILD_SHARED "Build CyBryd as shared libraries (needs shared CySokl and CySigyr)" ${BUILD_SHARED_LIBS})
option(CYBRYD_PLUGINS "Dynamic loading of language plugins; with CYBRYD_BUILD_SHARED, the runtimes are also built as plugins" ON)
option(CYBRYD_ALLOW_NATIVE_MODS "Allow mods with native code (not sandboxed), with the host's consent (ModPolicy)" OFF)
option(CYBRYD_INSTALL "Generate install and find_package(CyBryd) export rules" ${PROJECT_IS_TOP_LEVEL})

include(cmake/CyBrydTrace.cmake)

# ---------------------------------------------------------------------------
# Dependencies: CySokl and CySigyr (with script bindings). No third-party code in the core.
# ---------------------------------------------------------------------------
if(NOT TARGET CySokl::CySokl)
    find_package(CySokl 0.4.0 CONFIG REQUIRED)
endif()
if(NOT TARGET CySigyr::CySigyr)
    find_package(CySigyr 0.2.2 CONFIG REQUIRED)
endif()

# ---------------------------------------------------------------------------
# Guard rails (aligned with CySokl / CySigyr)
# ---------------------------------------------------------------------------
set(_cybryd_all_flags "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${CMAKE_BUILD_TYPE}}")
if(_cybryd_all_flags MATCHES "-march=native|-mtune=native|-ffast-math|-Ofast|/fp:fast")
    if(PROJECT_IS_TOP_LEVEL)
        message(FATAL_ERROR "CyBryd: -march=native / -ffast-math / -Ofast / /fp:fast are forbidden")
    else()
        message(WARNING "CyBryd: parent project uses -march=native / fast-math flags")
    endif()
endif()

# ---------------------------------------------------------------------------
# Sanitizers (directory scope, never exported)
# ---------------------------------------------------------------------------
if(CYBRYD_SANITIZE_ADDRESS)
    if(MSVC AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        add_compile_options(/fsanitize=address /Zi)
        add_compile_definitions(_DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
        add_link_options(/INCREMENTAL:NO /DEBUG)
        foreach(_cfg IN ITEMS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_DEBUG CMAKE_C_FLAGS_RELWITHDEBINFO)
            string(REGEX REPLACE "/RTC[1csu]+" "" ${_cfg} "${${_cfg}}")
        endforeach()
    elseif(MSVC)
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            message(FATAL_ERROR "clang-cl ASan needs the release CRT: use RelWithDebInfo or Release")
        endif()
        add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all /Oy-)
        add_compile_definitions(_DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
        foreach(_cfg IN ITEMS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_DEBUG CMAKE_C_FLAGS_RELWITHDEBINFO)
            string(REGEX REPLACE "/RTC[1csu]+" "" ${_cfg} "${${_cfg}}")
        endforeach()
        get_filename_component(_cybryd_llvm_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        file(GLOB _cybryd_clang_rt_dirs "${_cybryd_llvm_bin}/../lib/clang/*/lib/windows")
        if(_cybryd_clang_rt_dirs)
            list(GET _cybryd_clang_rt_dirs 0 CYBRYD_CLANG_RT_DIR)
            get_filename_component(CYBRYD_CLANG_RT_DIR "${CYBRYD_CLANG_RT_DIR}" ABSOLUTE)
            add_link_options("/LIBPATH:${CYBRYD_CLANG_RT_DIR}"
                             clang_rt.asan_dynamic-x86_64.lib
                             /wholearchive:clang_rt.asan_dynamic_runtime_thunk-x86_64.lib)
        endif()
    else()
        add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()

# CYSIGYR_REFLECT uses __COUNTER__, reported by Clang 23 under -Wpedantic as a C2y extension.
set(CYBRYD_COUNTER_WARNING_OFF "")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-Wc2y-extensions CYBRYD_HAS_WC2Y_EXTENSIONS)
    if(CYBRYD_HAS_WC2Y_EXTENSIONS)
        set(CYBRYD_COUNTER_WARNING_OFF -Wno-c2y-extensions)
    endif()
endif()

# ---------------------------------------------------------------------------
# Compiler flags helper
# ---------------------------------------------------------------------------
function(cybryd_apply_compiler_flags target)
    target_compile_features(${target} PUBLIC cxx_std_20)
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:inline /utf-8 /Zc:__cplusplus /EHsc
                                                 /wd4324)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            # No contraction, no fast math, as Cyngine compiles. Not /fp:precise: Clang 23 rejects it next to
            # -ffp-contract=off (-Woverriding-option), which CySkalyr's package passes on to its consumers.
            target_compile_options(${target} PRIVATE -Wconversion -Wsign-conversion -Wshadow
                                                     /clang:-ffp-contract=off /clang:-fno-fast-math)
        else()
            target_compile_options(${target} PRIVATE /fp:precise)
        endif()
        if(CYBRYD_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -fno-fast-math
            -Wnon-virtual-dtor -Woverloaded-virtual
        )
        if(CYBRYD_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
    if(CYBRYD_COUNTER_WARNING_OFF)
        target_compile_options(${target} PRIVATE ${CYBRYD_COUNTER_WARNING_OFF})
    endif()
endfunction()

if(CYBRYD_BUILD_SHARED)
    set(_cybryd_lib_type SHARED)
else()
    set(_cybryd_lib_type STATIC)
endif()

# cybryd_add_library(<target> <ExportName> SOURCES ... DEPS ...): CyBryd::<ExportName>.
# CYBRYD_SHARED=1 is propagated in shared builds; <TARGET>_BUILDING=1 marks the library's own sources.
function(cybryd_add_library name export_name)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPS" ${ARGN})
    add_library(${name} ${_cybryd_lib_type} ${ARG_SOURCES})
    add_library(CyBryd::${export_name} ALIAS ${name})
    cybryd_apply_compiler_flags(${name})
    target_include_directories(${name} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_link_libraries(${name} PUBLIC ${ARG_DEPS})
    set_target_properties(${name} PROPERTIES
        OUTPUT_NAME ${name}
        DEBUG_POSTFIX d
        EXPORT_NAME ${export_name}
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        WINDOWS_EXPORT_ALL_SYMBOLS OFF)
    string(TOUPPER "${name}" _upper)
    if(CYBRYD_BUILD_SHARED)
        target_compile_definitions(${name} PUBLIC CYBRYD_SHARED=1 PRIVATE ${_upper}_BUILDING=1)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# Libraries
# ---------------------------------------------------------------------------
cybryd_add_library(cybryd_core Core
    SOURCES
        src/core/ApiVersion.cpp
        src/core/ApiLibrary.cpp
        src/core/ApiProfile.cpp
        src/core/ApiSurface.cpp
        src/core/ObjectTable.cpp
        src/core/StaticBinding.cpp
        src/core/BrydHost.cpp
        src/core/Json.cpp
        src/core/Mod.cpp
        src/core/Plugin.cpp
    DEPS CySigyr::CySigyr CySokl::CySokl)
target_compile_definitions(cybryd_core PRIVATE
    CYBRYD_PLUGINS=$<BOOL:${CYBRYD_PLUGINS}>
    CYBRYD_ALLOW_NATIVE_MODS=$<BOOL:${CYBRYD_ALLOW_NATIVE_MODS}>)
if(CYBRYD_PLUGINS AND CMAKE_DL_LIBS)
    target_link_libraries(cybryd_core PRIVATE ${CMAKE_DL_LIBS})
endif()

cybryd_add_library(cybryd_sdk SDK
    SOURCES
        src/sdk/Binder.cpp
        src/sdk/CallableTracker.cpp
        src/sdk/ConnectionList.cpp
        src/sdk/MemberCache.cpp
        src/sdk/DebugAdapter.cpp
        src/sdk/Trace.cpp
    DEPS cybryd_core)
if(CYBRYD_TRACE)
    # Every runtime links the SDK: one place gives them all the shared CyInsightLib runtime.
    target_link_libraries(cybryd_sdk PUBLIC CyInsightLib::CyInsightLib)
    target_compile_definitions(cybryd_sdk PUBLIC CYBRYD_TRACE=1)
endif()

# Code generation (cpp.static) and the cybrydc library: what a project links to build its own cybrydc.
cybryd_add_library(cybryd_codegen Codegen
    SOURCES
        src/codegen/CppStaticTarget.cpp
    DEPS cybryd_core)
cybryd_add_library(cybryd_cybrydc Cybrydc
    SOURCES
        tools/cybrydc/Cybrydc.cpp
    DEPS cybryd_codegen cybryd_core)

set(_cybryd_export_targets cybryd_core cybryd_sdk cybryd_codegen cybryd_cybrydc)

if(CYBRYD_BUILD_CONFORMANCE)
    cybryd_add_library(cybryd_conformance Conformance
        SOURCES
            src/conformance/Fixtures.cpp
            src/conformance/Conformance.cpp
            src/conformance/NativeRuntime.cpp
        DEPS cybryd_sdk)
    list(APPEND _cybryd_export_targets cybryd_conformance)
endif()

if(CYBRYD_WITH_LUAU)
    include(cmake/CyBrydLuau.cmake)
    cybryd_add_library(cybryd_luau Luau
        SOURCES
            src/luau/LuauRuntime.cpp
            src/luau/LuauCompiler.cpp
            src/luau/LuauMath.cpp
            src/luau/LuauInt64.cpp
            src/luau/LuauDefinitions.cpp
        DEPS cybryd_sdk)
    target_link_libraries(cybryd_luau PRIVATE cybryd_luau_engine)
    target_compile_definitions(cybryd_luau PUBLIC CYBRYD_WITH_LUAU=1)
    list(APPEND _cybryd_export_targets cybryd_luau_engine cybryd_luau)
endif()

if(CYBRYD_WITH_LUAJIT)
    include(cmake/CyBrydLuaJIT.cmake)
    cybryd_add_library(cybryd_luajit LuaJIT
        SOURCES
            src/luajit/LuaJitRuntime.cpp
            src/luajit/LuaJitCompiler.cpp
            src/luajit/LuaJitMath.cpp
            src/luajit/LuaJitInt64.cpp
        DEPS cybryd_sdk)
    target_link_libraries(cybryd_luajit PRIVATE cybryd_luajit_engine)
    target_compile_definitions(cybryd_luajit PUBLIC CYBRYD_WITH_LUAJIT=1)
    list(APPEND _cybryd_export_targets cybryd_luajit_engine cybryd_luajit)
endif()

if(CYBRYD_WITH_ANGELSCRIPT)
    include(cmake/CyBrydAngelScript.cmake)
    cybryd_add_library(cybryd_angelscript AngelScript
        SOURCES
            src/angelscript/AngelScriptRuntime.cpp
            src/angelscript/AngelScriptDeclarations.cpp
            src/angelscript/AsApi.cpp
            src/angelscript/AsMath.cpp
        DEPS cybryd_sdk)
    target_link_libraries(cybryd_angelscript PRIVATE cybryd_angelscript_engine)
    target_compile_definitions(cybryd_angelscript PUBLIC CYBRYD_WITH_ANGELSCRIPT=1)
    list(APPEND _cybryd_export_targets cybryd_angelscript_engine cybryd_angelscript)
endif()

if(CYBRYD_WITH_WASM)
    include(cmake/CyBrydWasm.cmake)
    set(_cybryd_wasm_sources
        src/wasm/WasmBinary.cpp
        src/wasm/WasmRuntime.cpp
        src/wasm/WasmGuestCodegen.cpp)
    if(CYBRYD_WASM_WAMR)
        list(APPEND _cybryd_wasm_sources src/wasm/WamrEngine.cpp)
    endif()
    if(CYBRYD_WASM_WASM3)
        list(APPEND _cybryd_wasm_sources src/wasm/Wasm3Engine.cpp)
    endif()
    if(CYBRYD_WASM_WASMTIME)
        list(APPEND _cybryd_wasm_sources src/wasm/WasmtimeEngine.cpp)
    endif()
    cybryd_add_library(cybryd_wasm Wasm SOURCES ${_cybryd_wasm_sources} DEPS cybryd_sdk)
    target_link_libraries(cybryd_wasm PRIVATE ${_cybryd_wasm_engines})
    target_compile_definitions(cybryd_wasm PUBLIC CYBRYD_WITH_WASM=1)
    foreach(_engine IN ITEMS WAMR WASM3 WASMTIME)
        if(CYBRYD_WASM_${_engine})
            target_compile_definitions(cybryd_wasm PRIVATE CYBRYD_WASM_${_engine}=1)
        endif()
    endforeach()
    list(APPEND _cybryd_export_targets ${_cybryd_wasm_engines} cybryd_wasm)
endif()

if(CYBRYD_WITH_CSHARP)
    include(cmake/CyBrydCSharp.cmake)
    set(_cybryd_csharp_sources
        src/csharp/CSharpRuntime.cpp
        src/csharp/CSharpCodegen.cpp
        src/csharp/ManagedHost.cpp)
    if(ANDROID)
        list(APPEND _cybryd_csharp_sources src/csharp/MonoHost.cpp)
    endif()
    cybryd_add_library(cybryd_csharp CSharp SOURCES ${_cybryd_csharp_sources} DEPS cybryd_sdk)
    add_dependencies(cybryd_csharp cybryd_csharp_managed)
    target_compile_definitions(cybryd_csharp PUBLIC CYBRYD_WITH_CSHARP=1
        PRIVATE CYBRYD_CSHARP_BUILD_DIR="${CYBRYD_CSHARP_OUTPUT_DIR}")
    if(ANDROID)
        target_compile_definitions(cybryd_csharp PRIVATE CYBRYD_CSHARP_MONO=1)
    endif()
    if(CMAKE_DL_LIBS)
        target_link_libraries(cybryd_csharp PRIVATE ${CMAKE_DL_LIBS})
    endif()
    list(APPEND _cybryd_export_targets cybryd_csharp)
endif()

if(CYBRYD_WITH_PYTHON)
    # Refuses Android and shipping builds (CySigyr without editor metadata), finds CPython.
    include(cmake/CyBrydPython.cmake)
    cybryd_embed_text("${CMAKE_CURRENT_SOURCE_DIR}/src/python/cyngine.py"
                      "${CMAKE_CURRENT_BINARY_DIR}/cybryd_python/CyngineSource.h" kCyngineSource)
    cybryd_add_library(cybryd_python Python
        SOURCES
            src/python/PythonRuntime.cpp
            src/python/PythonCompiler.cpp
            src/python/PythonStubs.cpp
        DEPS cybryd_sdk)
    target_link_libraries(cybryd_python PRIVATE Python3::Python)
    target_include_directories(cybryd_python PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/cybryd_python")
    target_compile_definitions(cybryd_python PUBLIC CYBRYD_WITH_PYTHON=1)
    if(CYBRYD_PYTHON_HOME)
        target_compile_definitions(cybryd_python PRIVATE CYBRYD_PYTHON_HOME="${CYBRYD_PYTHON_HOME}")
    endif()
    list(APPEND _cybryd_export_targets cybryd_python)
endif()

if(CYBRYD_WITH_INTEROP)
    # Calls between scripts across runtimes (P11): the cy.interop library and the host's publications.
    cybryd_add_library(cybryd_interop Interop
        SOURCES src/interop/Interop.cpp
        DEPS cybryd_sdk)
    target_compile_definitions(cybryd_interop PUBLIC CYBRYD_WITH_INTEROP=1)
    list(APPEND _cybryd_export_targets cybryd_interop)
endif()

if(CYBRYD_WITH_GRAPH)
    # Graph model, palette, the 'nodal' runtime (interpreter) and the Luau transpiler (P6).
    cybryd_add_library(cybryd_graph Graph
        SOURCES
            src/graph/GraphModel.cpp
            src/graph/Program.cpp
            src/graph/Transpiler.cpp
            src/graph/Palette.cpp
            src/graph/NodalRuntime.cpp
        DEPS cybryd_sdk)
    target_compile_definitions(cybryd_graph PUBLIC CYBRYD_WITH_GRAPH=1)
    if(CYBRYD_WITH_LUAU)
        # Transpiled execution runs the generated Luau in a private Luau runtime.
        target_link_libraries(cybryd_graph PRIVATE cybryd_luau)
        target_compile_definitions(cybryd_graph PRIVATE CYBRYD_GRAPH_HAS_LUAU=1)
    endif()
    list(APPEND _cybryd_export_targets cybryd_graph)
endif()

if(CYBRYD_WITH_DEBUG)
    # Debug Adapter Protocol server over the runtimes of a BrydHost (P7): VS Code and other DAP clients.
    cybryd_add_library(cybryd_debug Debug
        SOURCES
            src/debug/DapTransport.cpp
            src/debug/DapServer.cpp
        DEPS cybryd_core)
    target_compile_definitions(cybryd_debug PUBLIC CYBRYD_WITH_DEBUG=1)
    # cybrydc debug: a DAP server for scripts launched from the editor.
    target_link_libraries(cybryd_cybrydc PRIVATE cybryd_debug)
    target_compile_definitions(cybryd_cybrydc PRIVATE CYBRYD_CYBRYDC_HAS_DEBUG=1)
    if(WIN32)
        target_link_libraries(cybryd_debug PRIVATE ws2_32)
    endif()
    list(APPEND _cybryd_export_targets cybryd_debug)
endif()

# Each runtime as a dynamic plugin (cybryd_<lang>_plugin), a thin wrapper exporting the C descriptor. Only in shared
# builds: a plugin shares the host's CyBryd and CySigyr. Not linked by anything; installed in <libdir>/cybryd/plugins.
set(_cybryd_plugin_targets)
if(CYBRYD_PLUGINS AND CYBRYD_BUILD_SHARED)
    foreach(_rt IN ITEMS luau luajit angelscript wasm csharp python)
        if(TARGET cybryd_${_rt})
            set(_src_luau LuauPlugin.cpp)
            set(_src_luajit LuaJitPlugin.cpp)
            set(_src_angelscript AngelScriptPlugin.cpp)
            set(_src_wasm WasmPlugin.cpp)
            set(_src_csharp CSharpPlugin.cpp)
            set(_src_python PythonPlugin.cpp)
            add_library(cybryd_${_rt}_plugin MODULE src/plugins/${_src_${_rt}})
            cybryd_apply_compiler_flags(cybryd_${_rt}_plugin)
            target_link_libraries(cybryd_${_rt}_plugin PRIVATE cybryd_${_rt})
            set_target_properties(cybryd_${_rt}_plugin PROPERTIES
                PREFIX ""
                CXX_VISIBILITY_PRESET hidden
                VISIBILITY_INLINES_HIDDEN ON)
            list(APPEND _cybryd_plugin_targets cybryd_${_rt}_plugin)
            # A plugin is loaded without PATH (its folder, then the application's): in the build tree, put the
            # prebuilt Wasmtime DLL beside it. Installed, it sits in bin/ with the other CyBryd DLLs.
            if(WIN32 AND _rt STREQUAL "wasm" AND TARGET cybryd_wasm_wasmtime_api)
                add_custom_command(TARGET cybryd_wasm_plugin POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "$<TARGET_FILE:cybryd_wasm_wasmtime_api>" "$<TARGET_FILE_DIR:cybryd_wasm_plugin>"
                    VERBATIM)
            endif()
            if(WIN32 AND _rt STREQUAL "python" AND EXISTS "${CYBRYD_PYTHON_DLL}")
                add_custom_command(TARGET cybryd_python_plugin POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CYBRYD_PYTHON_DLL}" "$<TARGET_FILE_DIR:cybryd_python_plugin>"
                    VERBATIM)
            endif()
        endif()
    endforeach()
endif()

add_library(cybryd INTERFACE)
add_library(CyBryd::CyBryd ALIAS cybryd)
target_link_libraries(cybryd INTERFACE cybryd_core cybryd_sdk)
if(CYBRYD_WITH_LUAU)
    target_link_libraries(cybryd INTERFACE cybryd_luau)
endif()
if(CYBRYD_WITH_LUAJIT)
    target_link_libraries(cybryd INTERFACE cybryd_luajit)
endif()
if(CYBRYD_WITH_ANGELSCRIPT)
    target_link_libraries(cybryd INTERFACE cybryd_angelscript)
endif()
if(CYBRYD_WITH_WASM)
    target_link_libraries(cybryd INTERFACE cybryd_wasm)
endif()
if(CYBRYD_WITH_CSHARP)
    target_link_libraries(cybryd INTERFACE cybryd_csharp)
endif()
if(CYBRYD_WITH_PYTHON)
    target_link_libraries(cybryd INTERFACE cybryd_python)
endif()
if(CYBRYD_WITH_GRAPH)
    target_link_libraries(cybryd INTERFACE cybryd_graph)
endif()
if(CYBRYD_WITH_INTEROP)
    target_link_libraries(cybryd INTERFACE cybryd_interop)
endif()
if(CYBRYD_WITH_DEBUG)
    target_link_libraries(cybryd INTERFACE cybryd_debug)
endif()
set_target_properties(cybryd PROPERTIES EXPORT_NAME CyBryd)
list(APPEND _cybryd_export_targets cybryd)

include(cmake/CyBrydStaticBindings.cmake)

# The stock cybrydc: the runtimes of this build, no project types (projects build their own, see Cybrydc.h).
if(CYBRYD_BUILD_TOOLS)
    add_executable(cybrydc tools/cybrydc/Main.cpp)
    add_executable(CyBryd::cybrydc ALIAS cybrydc)
    cybryd_apply_compiler_flags(cybrydc)
    target_link_libraries(cybrydc PRIVATE cybryd_cybrydc cybryd)
    list(APPEND _cybryd_export_targets cybrydc)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(CYBRYD_BUILD_TESTS)
    enable_testing()

    # Where the tests find their data: the source and build trees, unless a cross-compiled build runs its tests on
    # another machine (Android, scripts/build_android.py). CYBRYD_TEST_DATA_ROOT is then the directory the data is
    # copied to there: <root>/tests and <root>/LICENSE (sources), <root>/plugins (plugins), <root>/wasm (modules).
    set(CYBRYD_TEST_DATA_ROOT "" CACHE STRING "Cross-compiled tests: the directory of their data on the target")
    # Cross-compiling: the code generators the tests run at build time come from a native CyBryd build tree.
    set(CYBRYD_HOST_TOOLS_DIR "" CACHE PATH
        "Cross-compiling: a native CyBryd build tree holding cybrydc_conformance and cybrydc_wasm")
    if(CYBRYD_TEST_DATA_ROOT)
        set(_cybryd_test_src "${CYBRYD_TEST_DATA_ROOT}")
    else()
        set(_cybryd_test_src "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    # _cybryd_host_tool(<var> <name>): the generator <name> to run at build time (its target, or the host's copy).
    function(_cybryd_host_tool var name)
        if(NOT CMAKE_CROSSCOMPILING)
            set(${var} ${name} PARENT_SCOPE)
        elseif(CYBRYD_HOST_TOOLS_DIR)
            set(_suffix "")
            if(CMAKE_HOST_WIN32)
                set(_suffix ".exe")
            endif()
            set(${var} "${CYBRYD_HOST_TOOLS_DIR}/${name}${_suffix}" PARENT_SCOPE)
        else()
            set(${var} "" PARENT_SCOPE)
        endif()
    endfunction()

    # DLLs the tests load from outside the build tree: the sanitizer runtime, Wasmtime, CPython.
    function(cybryd_test_path test)
        set(_mods)
        foreach(_d IN ITEMS ${CYBRYD_CLANG_RT_DIR} ${CYBRYD_WASMTIME_RUNTIME_DIR} ${CYBRYD_PYTHON_RUNTIME_DIR})
            list(APPEND _mods "PATH=path_list_prepend:${_d}")
        endforeach()
        if(CYBRYD_TRACE)
            list(APPEND _mods "PATH=path_list_prepend:$<TARGET_FILE_DIR:CyInsightLib::CyInsightLib>")
        endif()
        if(_mods)
            set_tests_properties(${test} PROPERTIES ENVIRONMENT_MODIFICATION "${_mods}")
        endif()
    endfunction()

    function(cybryd_add_test name)
        add_executable(${name} ${ARGN})
        cybryd_apply_compiler_flags(${name})
        target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
        target_link_libraries(${name} PRIVATE CyBryd::CyBryd)
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES TIMEOUT 120)
        cybryd_test_path(${name})
    endfunction()

    cybryd_add_test(cybryd_core_tests
        tests/ApiVersionTests.cpp
        tests/ApiLibraryTests.cpp
        tests/ObjectTableTests.cpp
        tests/BrydHostTests.cpp
        tests/NumberTextTests.cpp
        tests/Main.cpp)
    target_link_libraries(cybryd_core_tests PRIVATE CyBryd::Conformance)

    if(TARGET cybryd_conformance)
        cybryd_add_test(cybryd_conformance_native tests/ConformanceNative.cpp)
        target_link_libraries(cybryd_conformance_native PRIVATE CyBryd::Conformance)
        if(CYBRYD_WITH_LUAU)
            cybryd_add_test(cybryd_conformance_luau tests/ConformanceLuau.cpp)
            target_link_libraries(cybryd_conformance_luau PRIVATE CyBryd::Conformance cybryd_luau_engine) # Luau parser for the .d.luau test
            target_compile_definitions(cybryd_conformance_luau PRIVATE
                CYBRYD_LUAU_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/luau")
        endif()
        if(CYBRYD_WITH_LUAJIT)
            # LuaJIT, and Luau beside it in the same binary when both are on (the coexistence test).
            cybryd_add_test(cybryd_conformance_luajit tests/ConformanceLuaJIT.cpp)
            target_link_libraries(cybryd_conformance_luajit PRIVATE CyBryd::Conformance)
            target_compile_definitions(cybryd_conformance_luajit PRIVATE
                CYBRYD_LUAJIT_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/luajit"
                CYBRYD_LUAU_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/luau")
        endif()
        if(CYBRYD_WITH_ANGELSCRIPT)
            cybryd_add_test(cybryd_conformance_angelscript tests/ConformanceAngelScript.cpp)
            target_link_libraries(cybryd_conformance_angelscript PRIVATE CyBryd::Conformance)
            target_compile_definitions(cybryd_conformance_angelscript PRIVATE
                CYBRYD_ANGELSCRIPT_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/angelscript")
        endif()
        if(CYBRYD_WITH_CSHARP AND NOT CMAKE_CROSSCOMPILING)
            # The C# runtime on CoreCLR (needs a .NET 8 runtime or later; sources compile with the SDK's Roslyn).
            cybryd_add_test(cybryd_csharp_tests tests/ConformanceCSharp.cpp)
            target_link_libraries(cybryd_csharp_tests PRIVATE CyBryd::Conformance)
            target_compile_definitions(cybryd_csharp_tests PRIVATE
                CYBRYD_CSHARP_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/csharp"
                CYBRYD_TEST_CSHARP_DIR="${CYBRYD_CSHARP_OUTPUT_DIR}")
            set_tests_properties(cybryd_csharp_tests PROPERTIES TIMEOUT 300)
            # .NET named with forward slashes (CMake's own separators), in a process of its own.
            if(CYBRYD_DOTNET)
                get_filename_component(_cybryd_dotnet_root "${CYBRYD_DOTNET}" DIRECTORY)
                target_compile_definitions(cybryd_csharp_tests PRIVATE CYBRYD_TEST_DOTNET_ROOT="${_cybryd_dotnet_root}")
                add_test(NAME cybryd_csharp_tests.RootWithForwardSlashes COMMAND cybryd_csharp_tests)
                set_tests_properties(cybryd_csharp_tests.RootWithForwardSlashes PROPERTIES TIMEOUT 120
                    ENVIRONMENT "CYBRYD_TEST_FILTER=CSharp_RootWithForwardSlashes")
                cybryd_test_path(cybryd_csharp_tests.RootWithForwardSlashes)
            endif()
        endif()
        if(CYBRYD_WITH_CSHARP)
            # Assemblies compiled at build time by cybrydc (the build machine's when cross-compiling): what a device
            # loads. The conformance suite runs from them (CoreCLR here, Mono on Android), and the C# example.
            _cybryd_host_tool(_cybryd_cs_compiler cybrydc_conformance)
            if(NOT _cybryd_cs_compiler)
                message(WARNING "CyBryd: cross-compiling without CYBRYD_HOST_TOOLS_DIR; the C# assembly tests are not built")
            else()
                set(_cybryd_cs_assemblies "${CMAKE_BINARY_DIR}/csharp_scripts")
                # Windows: the DLLs cybrydc loads (shared CyBryd and dependencies, sanitizer runtime, Wasmtime,
                # CyInsightLib) on PATH, as for the other build-time generators.
                set(_cybryd_cs_launcher)
                set(_cybryd_cs_command "${_cybryd_cs_compiler}")
                if(NOT CMAKE_CROSSCOMPILING) # the target, defined below
                    set(_cybryd_cs_command "$<TARGET_FILE:${_cybryd_cs_compiler}>")
                    if(WIN32 AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.27)
                        set(_prepend "--modify$<SEMICOLON>PATH=path_list_prepend:")
                        set(_mods)
                        foreach(_d IN ITEMS ${CYBRYD_CLANG_RT_DIR} ${CYBRYD_WASMTIME_RUNTIME_DIR} ${CYBRYD_PYTHON_RUNTIME_DIR})
                            string(APPEND _mods "${_prepend}${_d}$<SEMICOLON>")
                        endforeach()
                        if(CYBRYD_TRACE)
                            string(APPEND _mods "${_prepend}$<TARGET_FILE_DIR:CyInsightLib::CyInsightLib>$<SEMICOLON>")
                        endif()
                        set(_dll_dirs "$<TARGET_RUNTIME_DLL_DIRS:${_cybryd_cs_compiler}>")
                        string(APPEND _mods
                               "$<$<BOOL:${_dll_dirs}>:${_prepend}$<JOIN:${_dll_dirs},$<SEMICOLON>${_prepend}>>")
                        set(_cybryd_cs_launcher "${CMAKE_COMMAND}" -E env "${_mods}" --)
                    endif()
                endif()
                file(GLOB _cybryd_cs_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/csharp/*.cs")
                list(APPEND _cybryd_cs_sources "${CMAKE_CURRENT_SOURCE_DIR}/examples/csharp/hello.cs")
                if(CYBRYD_WITH_INTEROP)
                    list(APPEND _cybryd_cs_sources "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/Inventory.cs")
                endif()
                set(_cybryd_cs_dlls)
                foreach(_src IN LISTS _cybryd_cs_sources)
                    get_filename_component(_case "${_src}" NAME_WLE)
                    if(_case STREQUAL "load_error")
                        continue() # does not compile, on purpose
                    endif()
                    add_custom_command(
                        OUTPUT "${_cybryd_cs_assemblies}/${_case}.dll"
                        COMMAND ${_cybryd_cs_launcher} "${_cybryd_cs_command}" compile --runtime csharp
                                --profile conf.full --out "${_cybryd_cs_assemblies}/${_case}.dll" "${_src}"
                        DEPENDS "${_src}" ${_cybryd_cs_compiler}
                        COMMENT "Compiling ${_case}.cs with cybrydc"
                        COMMAND_EXPAND_LISTS
                        VERBATIM)
                    list(APPEND _cybryd_cs_dlls "${_cybryd_cs_assemblies}/${_case}.dll")
                endforeach()
                add_custom_target(cybryd_csharp_scripts ALL DEPENDS ${_cybryd_cs_dlls})
                set(_cybryd_cs_assembly_dir
                    "$<IF:$<BOOL:${CYBRYD_TEST_DATA_ROOT}>,${CYBRYD_TEST_DATA_ROOT}/csharp_scripts,${_cybryd_cs_assemblies}>")

                cybryd_add_test(cybryd_csharp_assembly_tests tests/ConformanceCSharpAssemblies.cpp)
                target_link_libraries(cybryd_csharp_assembly_tests PRIVATE CyBryd::Conformance)
                add_dependencies(cybryd_csharp_assembly_tests cybryd_csharp_scripts)
                target_compile_definitions(cybryd_csharp_assembly_tests PRIVATE
                    CYBRYD_CSHARP_ASSEMBLY_DIR="${_cybryd_cs_assembly_dir}"
                    CYBRYD_CSHARP_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/csharp")

                cybryd_add_test(cybryd_example_csharp examples/csharp/CSharpExample.cpp)
                target_link_libraries(cybryd_example_csharp PRIVATE CyBryd::Conformance)
                add_dependencies(cybryd_example_csharp cybryd_csharp_scripts)
                target_compile_definitions(cybryd_example_csharp PRIVATE
                    CYBRYD_EXAMPLE_CSHARP_SCRIPT="${_cybryd_cs_assembly_dir}/hello.dll")
            endif()
        endif()
        if(CYBRYD_WITH_PYTHON)
            # The suite, Python-specific tests, and the editor automation example (the P10 acceptance test).
            cybryd_add_test(cybryd_conformance_python tests/ConformancePython.cpp)
            target_link_libraries(cybryd_conformance_python PRIVATE CyBryd::Conformance)
            target_compile_definitions(cybryd_conformance_python PRIVATE
                CYBRYD_PYTHON_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/python")
            # Cases that start CPython themselves, each in a process of its own.
            foreach(_case IN ITEMS IgnoresPythonPath FailedStart)
                add_test(NAME cybryd_conformance_python.${_case} COMMAND cybryd_conformance_python)
                set_tests_properties(cybryd_conformance_python.${_case} PROPERTIES TIMEOUT 120
                    ENVIRONMENT "CYBRYD_TEST_FILTER=Python_${_case}")
                cybryd_test_path(cybryd_conformance_python.${_case})
            endforeach()
            cybryd_add_test(cybryd_example_python examples/python/PythonEditorExample.cpp)
            target_compile_definitions(cybryd_example_python PRIVATE
                CYBRYD_EXAMPLE_PYTHON_SCRIPT="${_cybryd_test_src}/examples/python/automation.py")
        endif()
        if(CYBRYD_WITH_INTEROP)
            # Calls between scripts across runtimes (P11): Luau -> C# with object handles, refusals, depth.
            cybryd_add_test(cybryd_interop_tests tests/InteropTests.cpp)
            target_link_libraries(cybryd_interop_tests PRIVATE CyBryd::Conformance)
            set_tests_properties(cybryd_interop_tests PROPERTIES TIMEOUT 300)
            target_compile_definitions(cybryd_interop_tests PRIVATE
                CYBRYD_INTEROP_CSHARP_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/Inventory.cs")
            if(TARGET cybryd_csharp_scripts)
                # The assembly cybrydc compiled: Android (Mono) loads assemblies, not sources.
                add_dependencies(cybryd_interop_tests cybryd_csharp_scripts)
                target_compile_definitions(cybryd_interop_tests PRIVATE
                    CYBRYD_INTEROP_CSHARP_ASSEMBLY="${_cybryd_cs_assembly_dir}/Inventory.dll")
            endif()
        endif()
        if(CYBRYD_WITH_LUAU AND CYBRYD_WITH_ANGELSCRIPT)
            # Both runtimes in one host and one binary: no symbol clash, both suites pass side by side.
            cybryd_add_test(cybryd_conformance_multi tests/ConformanceMulti.cpp)
            target_link_libraries(cybryd_conformance_multi PRIVATE CyBryd::Conformance)
            target_compile_definitions(cybryd_conformance_multi PRIVATE
                CYBRYD_LUAU_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/luau"
                CYBRYD_ANGELSCRIPT_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/angelscript")
        endif()

        # Code generation targets and cybrydc, in process.
        cybryd_add_test(cybryd_codegen_tests tests/CodegenTests.cpp)
        target_link_libraries(cybryd_codegen_tests PRIVATE CyBryd::Conformance CyBryd::Cybrydc)

        # A project's own cybrydc (here: the conformance fixtures). It generates the static bindings of
        # cybryd_static_tests at build time, like a game would for its libraries.
        add_executable(cybrydc_conformance tests/tools/CybrydcConformance.cpp)
        cybryd_apply_compiler_flags(cybrydc_conformance)
        target_link_libraries(cybrydc_conformance PRIVATE cybryd_cybrydc cybryd CyBryd::Conformance)

        if(CYBRYD_WITH_WASM)
            # The Wasm tests' own cybrydc (cy.math), then the guest modules and the tests (cmake/CyBrydWasmTests.cmake).
            add_executable(cybrydc_wasm tests/tools/CybrydcWasm.cpp)
            cybryd_apply_compiler_flags(cybrydc_wasm)
            target_link_libraries(cybrydc_wasm PRIVATE cybryd_cybrydc cybryd)
            include(cmake/CyBrydWasmTests.cmake)
        endif()

        _cybryd_host_tool(_cybryd_static_generator cybrydc_conformance)
        if((CYBRYD_WITH_LUAU OR CYBRYD_WITH_ANGELSCRIPT) AND NOT _cybryd_static_generator)
            message(WARNING "CyBryd: cross-compiling without CYBRYD_HOST_TOOLS_DIR; cybryd_static_tests is not built")
        elseif(CYBRYD_WITH_LUAU OR CYBRYD_WITH_ANGELSCRIPT)
            cybryd_add_test(cybryd_static_tests tests/StaticBindings.cpp)
            target_link_libraries(cybryd_static_tests PRIVATE CyBryd::Conformance)
            cybryd_add_static_bindings(cybryd_static_tests
                GENERATOR ${_cybryd_static_generator}
                PROFILE conf.full
                NAME conf_static
                RUNTIME_PATH ${CYBRYD_WASMTIME_RUNTIME_DIR} ${CYBRYD_PYTHON_RUNTIME_DIR})
            target_compile_definitions(cybryd_static_tests PRIVATE
                CYBRYD_LUAU_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/luau"
                CYBRYD_ANGELSCRIPT_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/angelscript")
        endif()
    endif()
    # Hostile scripts (tests/hostile), the same in every language of the build.
    if(TARGET cybryd_conformance)
        cybryd_add_test(cybryd_hostile_tests tests/HostileTests.cpp)
        target_link_libraries(cybryd_hostile_tests PRIVATE CyBryd::Conformance)
        set_tests_properties(cybryd_hostile_tests PROPERTIES TIMEOUT 300)
        target_compile_definitions(cybryd_hostile_tests PRIVATE
            CYBRYD_TEST_HOSTILE_DIR="${_cybryd_test_src}/tests/hostile")
        if(CYBRYD_TEST_HOSTILE_WASM_MODULE)
            add_dependencies(cybryd_hostile_tests cybryd_wasm_guest_modules)
            target_compile_definitions(cybryd_hostile_tests PRIVATE
                CYBRYD_TEST_HOSTILE_WASM="$<IF:$<BOOL:${CYBRYD_TEST_DATA_ROOT}>,${CYBRYD_TEST_DATA_ROOT}/wasm/hostile.wasm,${CYBRYD_TEST_HOSTILE_WASM_MODULE}>")
        endif()
    endif()

    # Language plugins (P5): one test plugin per refusal case, plus the runtime plugins of a shared build.
    set(_cybryd_test_plugins)
    foreach(_v IN ITEMS good bad_abi bad_cybryd bad_cysigyr bad_toolchain small_desc no_name null_desc no_query
                        name_mismatch create_fails)
        add_library(cybryd_test_plugin_${_v} MODULE tests/plugins/TestPlugin.cpp)
        cybryd_apply_compiler_flags(cybryd_test_plugin_${_v})
        target_link_libraries(cybryd_test_plugin_${_v} PRIVATE cybryd_core)
        target_compile_definitions(cybryd_test_plugin_${_v} PRIVATE CYBRYD_TEST_PLUGIN_VARIANT=${_v})
        set_target_properties(cybryd_test_plugin_${_v} PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden
                                                                  VISIBILITY_INLINES_HIDDEN ON)
        list(APPEND _cybryd_test_plugins cybryd_test_plugin_${_v})
    endforeach()
    cybryd_add_test(cybryd_plugin_tests tests/PluginTests.cpp)
    add_dependencies(cybryd_plugin_tests ${_cybryd_test_plugins} ${_cybryd_plugin_targets})
    target_compile_definitions(cybryd_plugin_tests PRIVATE
        CYBRYD_TEST_PLUGIN_DIR="$<IF:$<BOOL:${CYBRYD_TEST_DATA_ROOT}>,${CYBRYD_TEST_DATA_ROOT}/plugins,$<TARGET_FILE_DIR:cybryd_test_plugin_good>>"
        CYBRYD_TEST_PLUGIN_SUFFIX="${CMAKE_SHARED_MODULE_SUFFIX}"
        CYBRYD_TEST_DYNAMIC_PLUGINS=$<BOOL:${CYBRYD_PLUGINS}>
        CYBRYD_TEST_NOT_A_LIBRARY="${_cybryd_test_src}/LICENSE")
    if(_cybryd_plugin_targets AND TARGET cybryd_conformance)
        list(GET _cybryd_plugin_targets 0 _first_plugin)
        target_link_libraries(cybryd_plugin_tests PRIVATE CyBryd::Conformance)
        target_compile_definitions(cybryd_plugin_tests PRIVATE
            CYBRYD_TEST_RUNTIME_PLUGIN_DIR="$<IF:$<BOOL:${CYBRYD_TEST_DATA_ROOT}>,${CYBRYD_TEST_DATA_ROOT}/plugins,$<TARGET_FILE_DIR:${_first_plugin}>>"
            $<$<TARGET_EXISTS:cybryd_luau_plugin>:CYBRYD_TEST_LUAU_SCRIPTS="${_cybryd_test_src}/tests/conformance/luau">
            $<$<TARGET_EXISTS:cybryd_luajit_plugin>:CYBRYD_TEST_LUAJIT_SCRIPTS="${_cybryd_test_src}/tests/conformance/luajit">
            $<$<TARGET_EXISTS:cybryd_angelscript_plugin>:CYBRYD_TEST_ANGELSCRIPT_SCRIPTS="${_cybryd_test_src}/tests/conformance/angelscript">
            $<$<TARGET_EXISTS:cybryd_python_plugin>:CYBRYD_TEST_PYTHON_SCRIPTS="${_cybryd_test_src}/tests/conformance/python">
            $<$<TARGET_EXISTS:cybryd_wasm_plugin>:CYBRYD_TEST_HAVE_WASM_PLUGIN=1>)
    endif()
    # CPython is started once per process and never finalized (by design, see PythonRuntime.h): LeakSanitizer would
    # report its interpreter state at exit. The suppressions name CPython's library and extension modules only.
    if(CYBRYD_WITH_PYTHON AND CYBRYD_SANITIZE_ADDRESS AND NOT WIN32)
        foreach(_t IN ITEMS cybryd_conformance_python cybryd_example_python cybryd_plugin_tests cybryd_interop_tests
                            cybryd_hostile_tests)
            if(TEST ${_t})
                set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT
                    "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/lsan_python.supp")
            endif()
        endforeach()
    endif()

    # Debugging (P7): asynchronous stops in each runtime, the DAP server when CYBRYD_WITH_DEBUG is on.
    if(CYBRYD_BUILD_CONFORMANCE)
        cybryd_add_test(cybryd_debug_tests tests/DebugTests.cpp)
        target_link_libraries(cybryd_debug_tests PRIVATE CyBryd::Conformance)
        if(CYBRYD_WITH_GRAPH)
            target_compile_definitions(cybryd_debug_tests PRIVATE
                CYBRYD_TEST_GRAPHS_DIR="${_cybryd_test_src}/tests/graphs")
        endif()
    endif()

    # Tracing (P7): script scopes, metrics and logs captured in a .cytrace through CyInsightLib.
    if(CYBRYD_TRACE AND CYBRYD_BUILD_CONFORMANCE)
        cybryd_add_test(cybryd_trace_tests tests/TraceTests.cpp)
        target_link_libraries(cybryd_trace_tests PRIVATE CyBryd::Conformance CyInsightLib::Trace)
    endif()

    # Mods (P5): manifests, ModLoader, isolation, mods on disk, cybrydc mod check.
    if(CYBRYD_WITH_LUAU)
        cybryd_add_test(cybryd_mod_tests tests/ModTests.cpp)
        target_link_libraries(cybryd_mod_tests PRIVATE CyBryd::Cybrydc)
        target_compile_definitions(cybryd_mod_tests PRIVATE
            CYBRYD_TEST_MODS_DIR="${_cybryd_test_src}/tests/mods")
        if(CYBRYD_TEST_MOD_WASM_ENTRY)
            add_dependencies(cybryd_mod_tests cybryd_wasm_guest_modules)
            target_compile_definitions(cybryd_mod_tests PRIVATE
                CYBRYD_TEST_MOD_WASM_ENTRY="$<IF:$<BOOL:${CYBRYD_TEST_DATA_ROOT}>,${CYBRYD_TEST_DATA_ROOT}/wasm/mod_entry.wasm,${CYBRYD_TEST_MOD_WASM_ENTRY}>")
        endif()
    endif()

    # Nodal graphs (P6): model, palette, interpreter and transpiler, live editing, conformance in both modes.
    if(CYBRYD_WITH_GRAPH AND TARGET cybryd_conformance)
        cybryd_add_test(cybryd_graph_tests tests/GraphTests.cpp)
        target_link_libraries(cybryd_graph_tests PRIVATE CyBryd::Conformance CyBryd::Cybrydc)
        target_compile_definitions(cybryd_graph_tests PRIVATE
            CYBRYD_NODAL_CONFORMANCE_DIR="${_cybryd_test_src}/tests/conformance/nodal"
            CYBRYD_TEST_GRAPHS_DIR="${_cybryd_test_src}/tests/graphs")
    endif()

    # What CyBryd leaves in the heap (tests/HeapTests.cpp): the executable replaces the global operator new and counts
    # the live blocks, so CyBryd, CySokl and CySigyr must all be linked into it (static builds) and no sanitizer may
    # replace the operator new itself. One ctest test per case: each case runs in a process of its own.
    get_target_property(_cybryd_cysigyr_type CySigyr::Core TYPE)
    if(NOT CYBRYD_BUILD_SHARED AND NOT CYBRYD_SANITIZE_ADDRESS AND _cybryd_cysigyr_type STREQUAL "STATIC_LIBRARY"
       AND TARGET cybryd_conformance)
        add_executable(cybryd_heap_tests tests/HeapTests.cpp)
        cybryd_apply_compiler_flags(cybryd_heap_tests)
        target_include_directories(cybryd_heap_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
        target_link_libraries(cybryd_heap_tests PRIVATE CyBryd::CyBryd CyBryd::Conformance)
        set(_cybryd_heap_cases Heap_SiteCacheClear)
        if(CYBRYD_WITH_GRAPH)
            target_compile_definitions(cybryd_heap_tests PRIVATE CYBRYD_TEST_WITH_GRAPH=1)
            list(APPEND _cybryd_heap_cases Heap_Graph)
        endif()
        if(CYBRYD_WITH_ANGELSCRIPT)
            target_compile_definitions(cybryd_heap_tests PRIVATE CYBRYD_TEST_WITH_ANGELSCRIPT=1)
            list(APPEND _cybryd_heap_cases Heap_AngelScript)
        endif()
        if(CYBRYD_WITH_WASM AND CYBRYD_WASM_WAMR)
            target_compile_definitions(cybryd_heap_tests PRIVATE CYBRYD_TEST_WITH_WASM=1)
            list(APPEND _cybryd_heap_cases Heap_WasmWamr)
        endif()
        if(CYBRYD_WITH_CSHARP)
            target_compile_definitions(cybryd_heap_tests PRIVATE CYBRYD_TEST_WITH_CSHARP=1)
            list(APPEND _cybryd_heap_cases Heap_CSharpRefusal Heap_CSharpFailedStart)
        endif()
        if(CYBRYD_WITH_LUAU)
            target_compile_definitions(cybryd_heap_tests PRIVATE CYBRYD_TEST_WITH_LUAU=1)
            list(APPEND _cybryd_heap_cases Heap_TraceCaches)
        endif()
        foreach(_case IN LISTS _cybryd_heap_cases)
            add_test(NAME cybryd_heap_tests.${_case} COMMAND cybryd_heap_tests)
            set_tests_properties(cybryd_heap_tests.${_case} PROPERTIES TIMEOUT 120 ENVIRONMENT "CYBRYD_TEST_FILTER=${_case}")
            cybryd_test_path(cybryd_heap_tests.${_case})
        endforeach()
    endif()

    if(TARGET cybrydc)
        add_test(NAME cybrydc_info COMMAND cybrydc info)
        cybryd_test_path(cybrydc_info)
    endif()
endif()

# ---------------------------------------------------------------------------
# Install & package export: find_package(CyBryd CONFIG REQUIRED)
# ---------------------------------------------------------------------------
if(CYBRYD_INSTALL)
    install(TARGETS ${_cybryd_export_targets}
        EXPORT CyBrydTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
    install(DIRECTORY include/cybryd DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    if(CYBRYD_WITH_CSHARP)
        # The C# assemblies beside the executables (the runtime looks in <executable dir>/csharp).
        install(FILES "${CYBRYD_CSHARP_OUTPUT_DIR}/CyBryd.dll" "${CYBRYD_CSHARP_OUTPUT_DIR}/CyBryd.runtimeconfig.json"
                      "${CYBRYD_CSHARP_OUTPUT_DIR}/CyBryd.Compiler.dll"
                DESTINATION ${CMAKE_INSTALL_BINDIR}/csharp)
    endif()
    if(_cybryd_plugin_targets)
        install(TARGETS ${_cybryd_plugin_targets}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/cybryd/plugins
            RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/cybryd/plugins)
    endif()
    install(EXPORT CyBrydTargets
        FILE CyBrydTargets.cmake
        NAMESPACE CyBryd::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/CyBryd
    )
    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CyBrydConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/CyBrydConfig.cmake"
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/CyBryd
    )
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/CyBrydConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMinorVersion
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/CyBrydConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/CyBrydConfigVersion.cmake"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CyBrydStaticBindings.cmake"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/CyBryd
    )
    install(FILES LICENSE README.md README.fr.md VERSION.md THIRD_PARTY_NOTICES.md
        DESTINATION ${CMAKE_INSTALL_DOCDIR} OPTIONAL)
    install(DIRECTORY docs DESTINATION ${CMAKE_INSTALL_DOCDIR} OPTIONAL)
    install(DIRECTORY Documentation DESTINATION ${CMAKE_INSTALL_DOCDIR} OPTIONAL)
endif()
