# CyBryd - LuaJIT engine (third_party/luajit, MIT): LuaJIT's own build (src/Makefile, src/msvcbuild.bat) in CMake.
#
#   1. luajit.h from luajit_rolling.h and .relver (the rolling release's commit time), at configure time.
#   2. lj_arch.h is probed with the target compiler (a try_compile whose object carries the answers): architecture,
#      JIT, FFI, number mode, ABI. That gives DynASM's flags and buildvm's target definitions, as in the Makefile.
#   3. cmake/luajit-host, built for the build machine through ExternalProject (also when cross-compiling): minilua,
#      DynASM (vm_<arch>.dasc to buildvm_arch.h), buildvm.
#   4. buildvm writes the VM (lj_vm.obj on Windows, lj_vm.S elsewhere) and the generated headers; the engine is the
#      amalgamated ljamalg.c plus the VM, C linkage (lua_*, luaL_*, luaJIT_*): Luau's API has C++ linkage, so both
#      link into one binary. LuaJIT's headers are only seen by the LuaJIT runtime's sources.
#
# Targets: x64 and arm64 (Windows, Linux, Android). LuaJIT 2.1 builds there with GC64 (custom allocators allowed).

set(CYBRYD_LUAJIT_DIR "${PROJECT_SOURCE_DIR}/third_party/luajit" CACHE PATH "LuaJIT source tree")
set(_lj_src "${CYBRYD_LUAJIT_DIR}/src")
if(NOT EXISTS "${_lj_src}/lj_arch.h")
    message(FATAL_ERROR "CYBRYD_WITH_LUAJIT: no LuaJIT sources in CYBRYD_LUAJIT_DIR (${CYBRYD_LUAJIT_DIR})")
endif()
set(_lj_gen "${CMAKE_BINARY_DIR}/luajit/gen")
set(_lj_tools "${CMAKE_BINARY_DIR}/luajit/tools")
file(MAKE_DIRECTORY "${_lj_gen}")

# 1. luajit.h (host/genversion.lua).
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_lj_src}/luajit_rolling.h")
file(READ "${_lj_src}/luajit_rolling.h" _lj_header)
file(STRINGS "${CYBRYD_LUAJIT_DIR}/.relver" _lj_relver LIMIT_COUNT 1 REGEX "^[0-9]+")
if(NOT _lj_relver)
    message(FATAL_ERROR "CYBRYD_WITH_LUAJIT: ${CYBRYD_LUAJIT_DIR}/.relver holds no release number")
endif()
string(REGEX REPLACE "#error[^\n]*\n" "" _lj_header "${_lj_header}")
string(REPLACE "ROLLING" "${_lj_relver}" _lj_header "${_lj_header}")
file(CONFIGURE OUTPUT "${_lj_gen}/luajit.h" CONTENT "${_lj_header}" @ONLY)
set(CYBRYD_LUAJIT_VERSION "2.1.${_lj_relver}")

# 2. What lj_arch.h says about the target.
set(_lj_probe_flags LJ_TARGET_X64 LJ_TARGET_ARM64 LJ_LE LJ_HASJIT LJ_HASFFI LJ_DUALNUM LJ_ARCH_HASFPU LJ_ABI_SOFTFP
    LJ_NO_UNWIND LJ_ABI_PAUTH LJ_ABI_BRANCH_TRACK LJ_ABI_SHADOW_STACK LJ_GC64 LJ_FR2)
set(_lj_probe "#include \"lj_arch.h\"\n#define CYB_S2(x) #x\n#define CYB_S(x) CYB_S2(x)\n")
set(_lj_probe_text "\"CYBLJ:BITS=\" CYB_S(LJ_ARCH_BITS) \":VER=\" CYB_S(LJ_ARCH_VERSION)")
foreach(_f IN LISTS _lj_probe_flags)
    string(APPEND _lj_probe "#if defined(${_f}) && ${_f}\n#define CYB_${_f} \"1\"\n#else\n#define CYB_${_f} \"0\"\n#endif\n")
    string(APPEND _lj_probe_text " \":${_f}=\" CYB_${_f}")
endforeach()
string(APPEND _lj_probe "const char cybryd_luajit_probe[] = ${_lj_probe_text} \":END\";\n")
set(_lj_probe_dir "${CMAKE_BINARY_DIR}/luajit/probe")
file(WRITE "${_lj_probe_dir}/probe.c" "${_lj_probe}")
set(_lj_saved_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
try_compile(_lj_probe_ok "${_lj_probe_dir}/build" "${_lj_probe_dir}/probe.c"
            CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${_lj_src}"
            COPY_FILE "${_lj_probe_dir}/probe.lib"
            OUTPUT_VARIABLE _lj_probe_log)
set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_lj_saved_type}")
if(NOT _lj_probe_ok)
    message(FATAL_ERROR "CYBRYD_WITH_LUAJIT: cannot probe lj_arch.h for this target:\n${_lj_probe_log}")
endif()
file(STRINGS "${_lj_probe_dir}/probe.lib" _lj_probe_result REGEX "CYBLJ:.*:END" LIMIT_COUNT 1)
if(NOT _lj_probe_result MATCHES "CYBLJ:BITS=([0-9]+):VER=([0-9]*)")
    message(FATAL_ERROR "CYBRYD_WITH_LUAJIT: unexpected lj_arch.h probe result '${_lj_probe_result}'")
endif()
set(_lj_bits "${CMAKE_MATCH_1}")
set(_lj_ver "${CMAKE_MATCH_2}") # empty where LJ_ARCH_VERSION is not defined (x64), as in the Makefile
foreach(_f IN LISTS _lj_probe_flags)
    string(REGEX MATCH ":${_f}=([01])" _m "${_lj_probe_result}")
    set(_lj_${_f} "${CMAKE_MATCH_1}")
endforeach()

if(_lj_LJ_TARGET_X64)
    set(_lj_arch X64)
    set(_lj_dasc vm_x64.dasc)
elseif(_lj_LJ_TARGET_ARM64)
    set(_lj_arch ARM64)
    set(_lj_dasc vm_arm64.dasc)
else()
    message(FATAL_ERROR "CYBRYD_WITH_LUAJIT: CyBryd builds LuaJIT for x64 and arm64 only")
endif()
if(NOT _lj_bits EQUAL 64 OR NOT _lj_LJ_GC64 OR NOT _lj_LJ_LE)
    message(FATAL_ERROR "CYBRYD_WITH_LUAJIT: expected a 64-bit little-endian GC64 target (${_lj_probe_result})")
endif()

set(_lj_dasm_flags "-D ENDIAN_LE -D P64")
set(_lj_defines "LUAJIT_TARGET=LUAJIT_ARCH_${_lj_arch}")
foreach(_pair IN ITEMS "LJ_HASJIT;JIT" "LJ_HASFFI;FFI" "LJ_DUALNUM;DUALNUM")
    list(GET _pair 0 _f)
    list(GET _pair 1 _d)
    if(_lj_${_f})
        string(APPEND _lj_dasm_flags " -D ${_d}")
    endif()
endforeach()
if(_lj_LJ_ARCH_HASFPU)
    string(APPEND _lj_dasm_flags " -D FPU")
    string(APPEND _lj_defines " LJ_ARCH_HASFPU=1")
else()
    string(APPEND _lj_defines " LJ_ARCH_HASFPU=0")
endif()
if(NOT _lj_LJ_ABI_SOFTFP)
    string(APPEND _lj_dasm_flags " -D HFABI")
    string(APPEND _lj_defines " LJ_ABI_SOFTFP=0")
else()
    string(APPEND _lj_defines " LJ_ABI_SOFTFP=1")
endif()
if(_lj_LJ_NO_UNWIND)
    string(APPEND _lj_dasm_flags " -D NO_UNWIND")
    string(APPEND _lj_defines " LUAJIT_NO_UNWIND")
endif()
foreach(_pair IN ITEMS "LJ_ABI_PAUTH;PAUTH" "LJ_ABI_BRANCH_TRACK;BRANCH_TRACK" "LJ_ABI_SHADOW_STACK;SHADOW_STACK")
    list(GET _pair 0 _f)
    list(GET _pair 1 _d)
    if(_lj_${_f})
        string(APPEND _lj_dasm_flags " -D ${_d}")
        string(APPEND _lj_defines " ${_f}=1")
    endif()
endforeach()
string(APPEND _lj_dasm_flags " -D VER=${_lj_ver}")
if(WIN32)
    string(APPEND _lj_dasm_flags " -D WIN")
    string(APPEND _lj_defines " LUAJIT_OS=LUAJIT_OS_WINDOWS")
    set(_lj_vm_mode peobj)
    set(_lj_vm "${_lj_gen}/lj_vm.obj")
elseif(APPLE)
    string(APPEND _lj_defines " LUAJIT_OS=LUAJIT_OS_OSX")
    set(_lj_vm_mode machasm)
    set(_lj_vm "${_lj_gen}/lj_vm.S")
else()
    string(APPEND _lj_defines " LUAJIT_OS=LUAJIT_OS_LINUX")
    set(_lj_vm_mode elfasm)
    set(_lj_vm "${_lj_gen}/lj_vm.S")
endif()
message(STATUS "CyBryd LuaJIT ${CYBRYD_LUAJIT_VERSION}: ${_lj_dasc} (${_lj_dasm_flags})")

# 3. minilua and buildvm for the build machine.
set(CYBRYD_LUAJIT_HOST_C_COMPILER "" CACHE FILEPATH
    "Cross-compiling with LuaJIT: the build machine's C compiler for LuaJIT's build tools (default: found)")
if(NOT CMAKE_CROSSCOMPILING)
    set(_lj_host_cc "${CMAKE_C_COMPILER}")
elseif(CYBRYD_LUAJIT_HOST_C_COMPILER)
    set(_lj_host_cc "${CYBRYD_LUAJIT_HOST_C_COMPILER}")
else()
    if(CMAKE_HOST_WIN32)
        find_program(_lj_host_cc_found NAMES cl clang-cl clang gcc NO_CACHE)
    else()
        find_program(_lj_host_cc_found NAMES cc gcc clang NO_CACHE)
    endif()
    if(NOT _lj_host_cc_found)
        message(FATAL_ERROR "CYBRYD_WITH_LUAJIT: no C compiler for the build machine (CYBRYD_LUAJIT_HOST_C_COMPILER)")
    endif()
    set(_lj_host_cc "${_lj_host_cc_found}")
endif()
set(_lj_exe "${CMAKE_HOST_EXECUTABLE_SUFFIX}")
set(_lj_buildvm "${_lj_tools}/buildvm${_lj_exe}")
include(ExternalProject)
ExternalProject_Add(cybryd_luajit_host
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/cmake/luajit-host"
    BINARY_DIR "${CMAKE_BINARY_DIR}/luajit/host"
    CMAKE_ARGS
        "-DCMAKE_C_COMPILER=${_lj_host_cc}"
        -DCMAKE_BUILD_TYPE=Release
        "-DLUAJIT_SRC=${_lj_src}"
        "-DLUAJIT_GEN=${_lj_gen}"
        "-DLUAJIT_DASC=${_lj_dasc}"
        "-DLUAJIT_DASM_FLAGS=${_lj_dasm_flags}"
        "-DLUAJIT_DEFINES=${_lj_defines}"
        "-DLUAJIT_TOOLS_DIR=${_lj_tools}"
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config Release
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS "${_lj_buildvm}" "${_lj_gen}/buildvm_arch.h"
    BUILD_ALWAYS ON
    USES_TERMINAL_BUILD ON)

# 4. The VM, the generated headers, the engine.
set(_lj_libs lib_base.c lib_math.c lib_bit.c lib_string.c lib_table.c lib_io.c lib_os.c lib_package.c lib_debug.c
    lib_jit.c lib_ffi.c lib_buffer.c)
list(TRANSFORM _lj_libs PREPEND "${_lj_src}/")
set(_lj_headers)
foreach(_mode IN ITEMS bcdef ffdef libdef recdef)
    add_custom_command(OUTPUT "${_lj_gen}/lj_${_mode}.h"
        COMMAND "${_lj_buildvm}" -m ${_mode} -o "${_lj_gen}/lj_${_mode}.h" ${_lj_libs}
        DEPENDS cybryd_luajit_host "${_lj_buildvm}" ${_lj_libs}
        WORKING_DIRECTORY "${_lj_src}"
        VERBATIM)
    list(APPEND _lj_headers "${_lj_gen}/lj_${_mode}.h")
endforeach()
add_custom_command(OUTPUT "${_lj_gen}/lj_folddef.h"
    COMMAND "${_lj_buildvm}" -m folddef -o "${_lj_gen}/lj_folddef.h" "${_lj_src}/lj_opt_fold.c"
    DEPENDS cybryd_luajit_host "${_lj_buildvm}" "${_lj_src}/lj_opt_fold.c"
    WORKING_DIRECTORY "${_lj_src}"
    VERBATIM)
list(APPEND _lj_headers "${_lj_gen}/lj_folddef.h")
add_custom_command(OUTPUT "${_lj_vm}"
    COMMAND "${_lj_buildvm}" -m ${_lj_vm_mode} -o "${_lj_vm}"
    DEPENDS cybryd_luajit_host "${_lj_buildvm}"
    VERBATIM)
if(WIN32)
    set_source_files_properties("${_lj_vm}" PROPERTIES EXTERNAL_OBJECT ON GENERATED ON)
else()
    enable_language(ASM)
    set_source_files_properties("${_lj_vm}" PROPERTIES LANGUAGE ASM GENERATED ON)
endif()

add_library(cybryd_luajit_engine STATIC "${_lj_src}/ljamalg.c" "${_lj_vm}" ${_lj_headers})
add_library(CyBryd::LuaJITEngine ALIAS cybryd_luajit_engine)
target_include_directories(cybryd_luajit_engine SYSTEM PUBLIC
    $<BUILD_INTERFACE:${_lj_gen}> $<BUILD_INTERFACE:${_lj_src}>)
set_target_properties(cybryd_luajit_engine PROPERTIES
    OUTPUT_NAME cybryd_luajit_engine
    DEBUG_POSTFIX d
    EXPORT_NAME LuaJITEngine
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)
# Strings numbered in the order they are made: pairs() visits a table in the order of these numbers, which are drawn at
# random otherwise, and two runs of a game would differ. The hash of the strings keeps its random seed (no one sees it).
target_compile_definitions(cybryd_luajit_engine PRIVATE LUAJIT_SECURITY_STRID=0)
if(WIN32)
    target_compile_definitions(cybryd_luajit_engine PRIVATE _CRT_SECURE_NO_DEPRECATE _CRT_SECURE_NO_WARNINGS)
endif()
if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    target_compile_options(cybryd_luajit_engine PRIVATE /W0)
else()
    target_compile_options(cybryd_luajit_engine PRIVATE -w) # clang-cl takes it too
endif()
if(ANDROID)
    # Internal unwinding: the NDK's LLVM libunwind takes one FDE in __register_frame, where LuaJIT passes its CIE
    # (it does so only on macOS), so errors raised in JIT-compiled code could not unwind. The runtime never lets a
    # Lua error cross a C++ frame (LuaJitCommon.h), so the internal unwinder is enough.
    target_compile_definitions(cybryd_luajit_engine PRIVATE LUAJIT_UNWIND_INTERNAL)
elseif(NOT WIN32)
    # External unwinding (DWARF, also through JIT-compiled code). Windows always unwinds with SEH.
    target_compile_definitions(cybryd_luajit_engine PRIVATE LUAJIT_UNWIND_EXTERNAL)
endif()
if(NOT WIN32)
    target_compile_options(cybryd_luajit_engine PRIVATE -funwind-tables -fno-stack-protector
                           $<$<NOT:$<CONFIG:Debug>>:-fomit-frame-pointer>)
    target_link_libraries(cybryd_luajit_engine PUBLIC ${CMAKE_DL_LIBS} m)
endif()
# The JIT's machine code and the VM's stack handling are not instrumented: LuaJIT is built without sanitizers.
if(CYBRYD_SANITIZE_ADDRESS)
    if(MSVC AND CMAKE_C_COMPILER_ID STREQUAL "Clang")
        target_compile_options(cybryd_luajit_engine PRIVATE -fno-sanitize=address,undefined)
    elseif(NOT MSVC)
        target_compile_options(cybryd_luajit_engine PRIVATE -fno-sanitize=all)
    endif()
endif()
