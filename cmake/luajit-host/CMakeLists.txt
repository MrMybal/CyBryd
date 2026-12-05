# CyBryd - LuaJIT's build tools, built for the build machine (also when cross-compiling): minilua (runs DynASM), then
# buildvm for the target (its VM assembler, from vm_<arch>.dasc). Configured by cmake/CyBrydLuaJIT.cmake through
# ExternalProject:
#
#   LUAJIT_SRC        third_party/luajit/src
#   LUAJIT_GEN        where luajit.h already is (buildvm includes it) and where buildvm_arch.h goes
#   LUAJIT_DASC       vm_x64.dasc, vm_arm64.dasc ...
#   LUAJIT_DASM_FLAGS DynASM flags (-D P64 -D JIT ...)
#   LUAJIT_DEFINES    buildvm's target definitions (LUAJIT_TARGET=..., LJ_ARCH_HASFPU=1 ...)
#   LUAJIT_TOOLS_DIR  where minilua and buildvm go
cmake_minimum_required(VERSION 3.24)
project(CyBrydLuaJITHost LANGUAGES C)

foreach(_v IN ITEMS LUAJIT_SRC LUAJIT_GEN LUAJIT_DASC LUAJIT_TOOLS_DIR)
    if(NOT ${_v})
        message(FATAL_ERROR "${_v} is required")
    endif()
endforeach()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${LUAJIT_TOOLS_DIR}")
foreach(_config IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_config} "${LUAJIT_TOOLS_DIR}")
endforeach()
if(WIN32)
    add_compile_definitions(_CRT_SECURE_NO_DEPRECATE _CRT_SECURE_NO_WARNINGS)
endif()

add_executable(minilua "${LUAJIT_SRC}/host/minilua.c")
if(NOT WIN32)
    target_link_libraries(minilua PRIVATE m)
endif()

separate_arguments(_dasm_flags UNIX_COMMAND "${LUAJIT_DASM_FLAGS}")
add_custom_command(
    OUTPUT "${LUAJIT_GEN}/buildvm_arch.h"
    COMMAND minilua "${LUAJIT_SRC}/../dynasm/dynasm.lua" -LN ${_dasm_flags}
            -o "${LUAJIT_GEN}/buildvm_arch.h" "${LUAJIT_SRC}/${LUAJIT_DASC}"
    DEPENDS minilua "${LUAJIT_SRC}/${LUAJIT_DASC}"
    VERBATIM)

file(GLOB _buildvm_sources "${LUAJIT_SRC}/host/buildvm*.c")
add_executable(buildvm ${_buildvm_sources} "${LUAJIT_GEN}/buildvm_arch.h")
target_include_directories(buildvm PRIVATE "${LUAJIT_SRC}" "${LUAJIT_GEN}")
separate_arguments(_defines UNIX_COMMAND "${LUAJIT_DEFINES}")
target_compile_definitions(buildvm PRIVATE ${_defines})
