# CyBryd - AngelScript engine (third_party/angelscript, zlib).
# Builds the AngelScript library and the add-ons CyBryd registers (std::string, array<T>) as one static library,
# with AngelScript's own warning level: CyBryd's strict flags apply to CyBryd's sources only.
#
# AS_MAX_PORTABILITY: the engine only accepts the generic calling convention (asCALL_GENERIC). CyBryd registers
# everything through generic thunks over the CySigyr metadata anyway, and this drops the per-CPU assembly
# (as_callfunc_*.asm/.S): one build for x64, arm64 and every compiler.

set(CYBRYD_ANGELSCRIPT_DIR "${PROJECT_SOURCE_DIR}/third_party/angelscript" CACHE PATH "AngelScript source tree")
if(NOT EXISTS "${CYBRYD_ANGELSCRIPT_DIR}/include/angelscript.h")
    message(FATAL_ERROR "CYBRYD_WITH_ANGELSCRIPT: no AngelScript sources in CYBRYD_ANGELSCRIPT_DIR (${CYBRYD_ANGELSCRIPT_DIR})")
endif()

file(GLOB _cybryd_as_sources CONFIGURE_DEPENDS "${CYBRYD_ANGELSCRIPT_DIR}/source/*.cpp")
list(APPEND _cybryd_as_sources
    "${CYBRYD_ANGELSCRIPT_DIR}/add_on/scriptstdstring/scriptstdstring.cpp"
    "${CYBRYD_ANGELSCRIPT_DIR}/add_on/scriptstdstring/scriptstdstring_utils.cpp"
    "${CYBRYD_ANGELSCRIPT_DIR}/add_on/scriptarray/scriptarray.cpp")

add_library(cybryd_angelscript_engine STATIC ${_cybryd_as_sources})
add_library(CyBryd::AngelScriptEngine ALIAS cybryd_angelscript_engine)
target_compile_features(cybryd_angelscript_engine PUBLIC cxx_std_17)
target_include_directories(cybryd_angelscript_engine SYSTEM PUBLIC
    $<BUILD_INTERFACE:${CYBRYD_ANGELSCRIPT_DIR}/include>
    $<BUILD_INTERFACE:${CYBRYD_ANGELSCRIPT_DIR}/add_on>)
target_compile_definitions(cybryd_angelscript_engine PUBLIC AS_MAX_PORTABILITY)
set_target_properties(cybryd_angelscript_engine PROPERTIES
    OUTPUT_NAME cybryd_angelscript_engine
    DEBUG_POSTFIX d
    EXPORT_NAME AngelScriptEngine
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
if(WIN32)
    target_compile_definitions(cybryd_angelscript_engine PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(MSVC)
    # /wd4828: a few upstream files hold Latin-1 bytes in comments, which /utf-8 reports.
    target_compile_options(cybryd_angelscript_engine PRIVATE /EHsc /utf-8 /W1 /wd4828)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_compile_options(cybryd_angelscript_engine PRIVATE -Wno-everything)
    endif()
else()
    target_compile_options(cybryd_angelscript_engine PRIVATE -fno-strict-aliasing -w)
endif()

# UBSan, for the engine only (every other check, ASan and CyBryd's own code stay instrumented):
#  - alignment: AngelScript bytecode is a stream of 32-bit words with 64-bit pointers stored inline (asBC_OBJTYPE,
#    asBC_PshGPtr, ...), so those stores are 4-byte aligned by design; x64 and arm64 accept them;
#  - signed-integer-overflow, shift: the VM computes script integer arithmetic with C++ signed operations, so a
#    script whose `int` wraps (legal in AngelScript) would otherwise abort the host;
#  - nonnull-attribute: the bytecode loader copies empty buffers with memcpy(nullptr, nullptr, 0) (glibc declares
#    memcpy's pointers nonnull).
if(CYBRYD_SANITIZE_ADDRESS AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(cybryd_angelscript_engine PRIVATE -fno-sanitize=alignment,signed-integer-overflow,shift,nonnull-attribute)
endif()
