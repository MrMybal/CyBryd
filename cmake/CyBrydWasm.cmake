# CyBryd - Wasm engines (third_party/wamr, third_party/wasm3, third_party/wasmtime).
# Each engine is optional (CYBRYD_WASM_WAMR, CYBRYD_WASM_WASM3, CYBRYD_WASM_WASMTIME); at least one is needed.
# WAMR and Wasm3 are built from source as static libraries with their own warning level (CyBryd's strict flags apply
# to CyBryd's sources only). Wasmtime is the prebuilt C API (a shared library), imported as is.
#
# Defines the targets cybryd_wasm_wamr, cybryd_wasm_wasm3 and cybryd_wasm_wasmtime (the ones that are ON), and
# _cybryd_wasm_engines (their list).

option(CYBRYD_WASM_WAMR "Wasm engine: WAMR (fast interpreter)" ON)
option(CYBRYD_WASM_WASM3 "Wasm engine: Wasm3 (interpreter)" ON)
option(CYBRYD_WASM_WASMTIME "Wasm engine: Wasmtime (prebuilt C API, JIT; desktop only)" OFF)

if(NOT CYBRYD_WASM_WAMR AND NOT CYBRYD_WASM_WASM3 AND NOT CYBRYD_WASM_WASMTIME)
    message(FATAL_ERROR "CYBRYD_WITH_WASM: turn on at least one engine (CYBRYD_WASM_WAMR, _WASM3, _WASMTIME)")
endif()

set(_cybryd_wasm_engines)

function(_cybryd_wasm_engine_flags target)
    set_target_properties(${target} PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        DEBUG_POSTFIX d)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W0 /utf-8)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
            target_compile_options(${target} PRIVATE -Wno-everything)
        endif()
    else()
        target_compile_options(${target} PRIVATE -w -fno-strict-aliasing)
    endif()
endfunction()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|x64)$")
    set(_cybryd_wasm_arch X86_64)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    set(_cybryd_wasm_arch AARCH64)
else()
    set(_cybryd_wasm_arch "")
endif()

# ---------------------------------------------------------------------------
# WAMR: classic build with the fast interpreter, no AOT/JIT, no WASI, no libc, software bounds checks (no signal
# handler is installed in the host process) and instruction metering.
# ---------------------------------------------------------------------------
if(CYBRYD_WASM_WAMR)
    set(CYBRYD_WAMR_DIR "${PROJECT_SOURCE_DIR}/third_party/wamr" CACHE PATH "WAMR source tree")
    if(NOT EXISTS "${CYBRYD_WAMR_DIR}/core/iwasm/include/wasm_export.h")
        message(FATAL_ERROR "CYBRYD_WASM_WAMR: no WAMR sources in CYBRYD_WAMR_DIR (${CYBRYD_WAMR_DIR})")
    endif()
    if(NOT _cybryd_wasm_arch)
        message(FATAL_ERROR "CYBRYD_WASM_WAMR: unsupported processor ${CMAKE_SYSTEM_PROCESSOR} (x86_64 and arm64 are)")
    endif()
    set(_w "${CYBRYD_WAMR_DIR}/core")
    file(GLOB _wamr_sources CONFIGURE_DEPENDS
        "${_w}/iwasm/common/*.c"
        "${_w}/shared/utils/*.c"
        "${_w}/shared/mem-alloc/ems/*.c")
    list(REMOVE_ITEM _wamr_sources "${_w}/iwasm/common/wasm_c_api.c")
    list(APPEND _wamr_sources
        "${_w}/iwasm/common/arch/invokeNative_general.c"
        "${_w}/iwasm/interpreter/wasm_loader.c"
        "${_w}/iwasm/interpreter/wasm_runtime.c"
        "${_w}/iwasm/interpreter/wasm_interp_fast.c"
        "${_w}/shared/mem-alloc/mem_alloc.c"
        "${PROJECT_SOURCE_DIR}/src/wasm/WamrCApiStub.c")
    if(WIN32)
        set(_wamr_platform "${_w}/shared/platform/windows")
        file(GLOB _wamr_platform_sources CONFIGURE_DEPENDS "${_wamr_platform}/*.c" "${_wamr_platform}/*.cpp"
            "${_w}/shared/platform/common/memory/*.c")
        list(REMOVE_ITEM _wamr_platform_sources "${_wamr_platform}/win_file.c")
        set(_wamr_platform_defs BH_PLATFORM_WINDOWS HAVE_STRUCT_TIMESPEC _WINSOCK_DEPRECATED_NO_WARNINGS)
    elseif(ANDROID)
        set(_wamr_platform "${_w}/shared/platform/android")
        set(_wamr_platform_defs BH_PLATFORM_ANDROID)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(_wamr_platform "${_w}/shared/platform/linux")
        set(_wamr_platform_defs BH_PLATFORM_LINUX)
    else()
        message(FATAL_ERROR "CYBRYD_WASM_WAMR: unsupported system ${CMAKE_SYSTEM_NAME} (Windows, Linux, Android are)")
    endif()
    if(NOT WIN32)
        file(GLOB _wamr_platform_sources CONFIGURE_DEPENDS "${_wamr_platform}/*.c"
            "${_w}/shared/platform/common/posix/*.c")
        list(REMOVE_ITEM _wamr_platform_sources
            "${_w}/shared/platform/common/posix/posix_file.c"
            "${_w}/shared/platform/common/posix/posix_clock.c"
            "${_w}/shared/platform/common/posix/posix_socket.c")
        include(CheckSymbolExists)
        set(CMAKE_REQUIRED_DEFINITIONS -D_GNU_SOURCE)
        check_symbol_exists(mremap "sys/mman.h" CYBRYD_WAMR_HAVE_MREMAP)
        unset(CMAKE_REQUIRED_DEFINITIONS)
        if(CYBRYD_WAMR_HAVE_MREMAP)
            list(APPEND _wamr_platform_defs WASM_HAVE_MREMAP=1 _GNU_SOURCE)
        else()
            list(APPEND _wamr_platform_defs WASM_HAVE_MREMAP=0)
            file(GLOB _wamr_mremap CONFIGURE_DEPENDS "${_w}/shared/platform/common/memory/*.c")
            list(APPEND _wamr_platform_sources ${_wamr_mremap})
        endif()
    endif()

    add_library(cybryd_wasm_wamr STATIC ${_wamr_sources} ${_wamr_platform_sources})
    add_library(CyBryd::WasmWamr ALIAS cybryd_wasm_wamr)
    _cybryd_wasm_engine_flags(cybryd_wasm_wamr)
    set_target_properties(cybryd_wasm_wamr PROPERTIES EXPORT_NAME WasmWamr)
    target_include_directories(cybryd_wasm_wamr SYSTEM PUBLIC
        $<BUILD_INTERFACE:${_w}/iwasm/include>)
    target_include_directories(cybryd_wasm_wamr PRIVATE
        "${_w}" "${_w}/iwasm/common" "${_w}/iwasm/interpreter" "${_w}/shared/utils" "${_w}/shared/mem-alloc"
        "${_wamr_platform}" "${_w}/shared/platform/include")
    # A static library: no dllimport / dllexport on the API.
    target_compile_definitions(cybryd_wasm_wamr PUBLIC WASM_RUNTIME_API_EXTERN=)
    target_compile_definitions(cybryd_wasm_wamr PRIVATE
        BUILD_TARGET_${_cybryd_wasm_arch}
        BUILD_TARGET="${_cybryd_wasm_arch}"
        ${_wamr_platform_defs}
        BH_MALLOC=wasm_runtime_malloc
        BH_FREE=wasm_runtime_free
        # Without wasm_c_api.c: see src/wasm/WamrCApiStub.c.
        wasm_trap_delete=cybryd_wamr_trap_delete
        WASM_ENABLE_INTERP=1
        WASM_ENABLE_FAST_INTERP=1
        WASM_ENABLE_AOT=0
        WASM_ENABLE_JIT=0
        WASM_ENABLE_FAST_JIT=0
        WASM_ENABLE_BULK_MEMORY=1
        WASM_ENABLE_REF_TYPES=1
        WASM_ENABLE_SIMD=0
        WASM_ENABLE_LIBC_BUILTIN=0
        WASM_ENABLE_LIBC_WASI=0
        WASM_ENABLE_MULTI_MODULE=0
        WASM_ENABLE_SHARED_MEMORY=0
        WASM_ENABLE_THREAD_MGR=0
        WASM_ENABLE_INSTRUCTION_METERING=1
        WASM_ENABLE_APP_FRAMEWORK=0
        WASM_DISABLE_HW_BOUND_CHECK=1
        WASM_DISABLE_STACK_HW_BOUND_CHECK=1)
    # Computed-goto dispatch wherever the compiler has it (clang does on Windows too, without defining __GNUC__).
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_definitions(cybryd_wasm_wamr PRIVATE WASM_ENABLE_LABELS_AS_VALUES=1)
    endif()
    if(NOT WIN32)
        find_package(Threads REQUIRED)
        target_link_libraries(cybryd_wasm_wamr PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
        if(ANDROID)
            target_link_libraries(cybryd_wasm_wamr PUBLIC log) # os_printf writes to logcat (__android_log_vprint)
        else()
            target_link_libraries(cybryd_wasm_wamr PUBLIC m)
        endif()
    else()
        target_link_libraries(cybryd_wasm_wamr PUBLIC ws2_32)
        # platform_common.h declares WAMR's allocator __declspec(dllimport) whenever _MSC_BUILD is defined, which
        # only fits a WAMR DLL: this is a static library.
        target_compile_options(cybryd_wasm_wamr PRIVATE -U_MSC_BUILD)
    endif()
    # UBSan: the interpreter reads unaligned immediates from its own bytecode by design.
    # ASan: WAMR detects a native stack overflow by comparing the address of a local with the thread's stack bounds;
    # the fake stack frames of use-after-return detection (on by default on Linux) live in the heap and look like
    # an overflow, so WAMR keeps its locals on the real stack.
    if(CYBRYD_SANITIZE_ADDRESS AND CMAKE_C_COMPILER_ID MATCHES "Clang")
        target_compile_options(cybryd_wasm_wamr PRIVATE -fno-sanitize=alignment,function)
        if(NOT WIN32)
            target_compile_options(cybryd_wasm_wamr PRIVATE -fsanitize-address-use-after-return=never)
        endif()
    elseif(CYBRYD_SANITIZE_ADDRESS AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
        # GCC has no -fsanitize=function.
        target_compile_options(cybryd_wasm_wamr PRIVATE -fno-sanitize=alignment --param=asan-use-after-return=0)
    endif()
    list(APPEND _cybryd_wasm_engines cybryd_wasm_wamr)
endif()

# ---------------------------------------------------------------------------
# Wasm3: every source; the yield hook m3_Yield is renamed to cybryd_wasm3_yield (defined by CyBryd's adapter)
# everywhere but in m3_core.c, which keeps Wasm3's own default. d_m3CyBrydLoopYield turns on CyBryd's patch that
# also calls the hook at every loop iteration (see third_party/wasm3/CYBRYD.md).
# ---------------------------------------------------------------------------
if(CYBRYD_WASM_WASM3)
    set(CYBRYD_WASM3_DIR "${PROJECT_SOURCE_DIR}/third_party/wasm3" CACHE PATH "Wasm3 source tree")
    if(NOT EXISTS "${CYBRYD_WASM3_DIR}/source/wasm3.h")
        message(FATAL_ERROR "CYBRYD_WASM_WASM3: no Wasm3 sources in CYBRYD_WASM3_DIR (${CYBRYD_WASM3_DIR})")
    endif()
    file(GLOB _wasm3_sources CONFIGURE_DEPENDS "${CYBRYD_WASM3_DIR}/source/*.c")
    add_library(cybryd_wasm_wasm3 STATIC ${_wasm3_sources})
    add_library(CyBryd::WasmWasm3 ALIAS cybryd_wasm_wasm3)
    _cybryd_wasm_engine_flags(cybryd_wasm_wasm3)
    set_target_properties(cybryd_wasm_wasm3 PROPERTIES EXPORT_NAME WasmWasm3)
    target_include_directories(cybryd_wasm_wasm3 SYSTEM PUBLIC $<BUILD_INTERFACE:${CYBRYD_WASM3_DIR}/source>)
    target_compile_definitions(cybryd_wasm_wasm3 PUBLIC d_m3HasWASI=0 d_m3CyBrydLoopYield=1)
    foreach(_src IN LISTS _wasm3_sources)
        get_filename_component(_name "${_src}" NAME)
        if(NOT _name STREQUAL "m3_core.c")
            set_source_files_properties("${_src}" TARGET_DIRECTORY cybryd_wasm_wasm3
                PROPERTIES COMPILE_DEFINITIONS "m3_Yield=cybryd_wasm3_yield")
        endif()
    endforeach()
    if(NOT WIN32 AND NOT ANDROID)
        target_link_libraries(cybryd_wasm_wasm3 PUBLIC m)
    endif()
    if(CYBRYD_SANITIZE_ADDRESS AND CMAKE_C_COMPILER_ID MATCHES "Clang")
        target_compile_options(cybryd_wasm_wasm3 PRIVATE -fno-sanitize=alignment,function)
    elseif(CYBRYD_SANITIZE_ADDRESS AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
        target_compile_options(cybryd_wasm_wasm3 PRIVATE -fno-sanitize=alignment) # GCC has no -fsanitize=function
    endif()
    list(APPEND _cybryd_wasm_engines cybryd_wasm_wasm3)
endif()

# ---------------------------------------------------------------------------
# Wasmtime: the prebuilt C API (include/, lib/<platform>/). The shared library is installed next to CyBryd's
# binaries; programs that run from the build tree need its directory (CYBRYD_WASMTIME_RUNTIME_DIR) in their PATH.
# ---------------------------------------------------------------------------
if(CYBRYD_WASM_WASMTIME)
    set(CYBRYD_WASMTIME_DIR "${PROJECT_SOURCE_DIR}/third_party/wasmtime" CACHE PATH "Wasmtime C API (include/, lib/)")
    if(NOT EXISTS "${CYBRYD_WASMTIME_DIR}/include/wasmtime.h")
        message(FATAL_ERROR "CYBRYD_WASM_WASMTIME: no Wasmtime C API in CYBRYD_WASMTIME_DIR (${CYBRYD_WASMTIME_DIR})")
    endif()
    if(WIN32 AND _cybryd_wasm_arch STREQUAL "X86_64")
        set(_wt_lib "${CYBRYD_WASMTIME_DIR}/lib/x86_64-windows")
        set(CYBRYD_WASMTIME_RUNTIME_DIR "${_wt_lib}")
        set(_wt_shared "${_wt_lib}/wasmtime.dll")
        set(_wt_import "${_wt_lib}/wasmtime.dll.lib")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
        string(TOLOWER "${_cybryd_wasm_arch}" _wt_arch)
        set(_wt_lib "${CYBRYD_WASMTIME_DIR}/lib/${_wt_arch}-linux")
        set(CYBRYD_WASMTIME_RUNTIME_DIR "${_wt_lib}")
        set(_wt_shared "${_wt_lib}/libwasmtime.so")
        set(_wt_import "")
    else()
        message(FATAL_ERROR "CYBRYD_WASM_WASMTIME: no prebuilt Wasmtime for this platform (Windows x64, Linux)")
    endif()
    if(NOT EXISTS "${_wt_shared}")
        message(FATAL_ERROR "CYBRYD_WASM_WASMTIME: ${_wt_shared} is missing")
    endif()
    add_library(cybryd_wasm_wasmtime_api SHARED IMPORTED GLOBAL)
    set_target_properties(cybryd_wasm_wasmtime_api PROPERTIES
        IMPORTED_LOCATION "${_wt_shared}"
        INTERFACE_INCLUDE_DIRECTORIES "${CYBRYD_WASMTIME_DIR}/include")
    if(_wt_import)
        set_target_properties(cybryd_wasm_wasmtime_api PROPERTIES IMPORTED_IMPLIB "${_wt_import}")
    endif()
    # An INTERFACE wrapper for the export set: the imported target in the build tree, the installed copy after.
    add_library(cybryd_wasm_wasmtime INTERFACE)
    if(WIN32)
        set(_wt_installed "$<INSTALL_PREFIX>/${CMAKE_INSTALL_LIBDIR}/wasmtime.dll.lib")
    else()
        set(_wt_installed "$<INSTALL_PREFIX>/${CMAKE_INSTALL_LIBDIR}/libwasmtime.so")
    endif()
    target_link_libraries(cybryd_wasm_wasmtime INTERFACE
        $<BUILD_INTERFACE:cybryd_wasm_wasmtime_api>
        $<INSTALL_INTERFACE:${_wt_installed}>)
    set_target_properties(cybryd_wasm_wasmtime PROPERTIES EXPORT_NAME WasmWasmtime)
    if(CYBRYD_INSTALL)
        if(WIN32)
            install(FILES "${_wt_shared}" DESTINATION ${CMAKE_INSTALL_BINDIR})
        else()
            install(FILES "${_wt_shared}" DESTINATION ${CMAKE_INSTALL_LIBDIR})
        endif()
        if(_wt_import)
            install(FILES "${_wt_import}" DESTINATION ${CMAKE_INSTALL_LIBDIR})
        endif()
    endif()
    list(APPEND _cybryd_wasm_engines cybryd_wasm_wasmtime)
endif()
