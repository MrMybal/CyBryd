# CyBryd - Luau engine (third_party/luau, MIT).
# Builds the parts of Luau the runtime needs (Common, Ast, Bytecode, Compiler, VM) as one static library,
# with Luau's own warning settings: CyBryd's strict flags apply to CyBryd's sources only. Luau keeps C++
# linkage for its lua_* API (LUAU_EXTERN_C off), so it never clashes with LuaJIT's C symbols.

set(CYBRYD_LUAU_DIR "${PROJECT_SOURCE_DIR}/third_party/luau" CACHE PATH "Luau source tree")
if(NOT EXISTS "${CYBRYD_LUAU_DIR}/VM/include/lua.h")
    message(FATAL_ERROR "CYBRYD_WITH_LUAU: no Luau sources in CYBRYD_LUAU_DIR (${CYBRYD_LUAU_DIR})")
endif()

set(_cybryd_luau_sources "")
foreach(_part IN ITEMS Common Ast Bytecode Compiler VM)
    file(GLOB _part_sources CONFIGURE_DEPENDS "${CYBRYD_LUAU_DIR}/${_part}/src/*.cpp")
    list(APPEND _cybryd_luau_sources ${_part_sources})
endforeach()

add_library(cybryd_luau_engine STATIC ${_cybryd_luau_sources})
add_library(CyBryd::LuauEngine ALIAS cybryd_luau_engine)
target_compile_features(cybryd_luau_engine PUBLIC cxx_std_17)
foreach(_part IN ITEMS Common Ast Bytecode Compiler VM)
    target_include_directories(cybryd_luau_engine SYSTEM PUBLIC $<BUILD_INTERFACE:${CYBRYD_LUAU_DIR}/${_part}/include>)
endforeach()
set_target_properties(cybryd_luau_engine PROPERTIES
    OUTPUT_NAME cybryd_luau_engine
    DEBUG_POSTFIX d
    EXPORT_NAME LuauEngine
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
if(WIN32)
    target_compile_definitions(cybryd_luau_engine PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(MSVC)
    target_compile_options(cybryd_luau_engine PRIVATE /EHsc /utf-8 /W3)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_compile_options(cybryd_luau_engine PRIVATE -Wno-unused-parameter -Wno-unknown-warning-option)
    endif()
else()
    target_compile_options(cybryd_luau_engine PRIVATE -fno-math-errno -Wno-unused)
endif()

# clang-cl + AddressSanitizer on Windows x64: the catch funclet of luaD_rawrunprotected reads the caught
# lua_exception through an instrumented frame and faults. Only the file holding Luau's exception boundary
# (ldo.cpp) is built without ASan; the rest of Luau and all of CyBryd stay instrumented.
if(CYBRYD_SANITIZE_ADDRESS AND MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set_source_files_properties("${CYBRYD_LUAU_DIR}/VM/src/ldo.cpp" TARGET_DIRECTORY cybryd_luau_engine
        PROPERTIES COMPILE_OPTIONS "-fno-sanitize=address")
endif()

# UBSan, for the engine only: Luau converts any number of a script to an integer first (luai_num2int, os.date) and
# checks what it got afterwards, and computes dates and shifts from numbers a script may set to anything.
if(CYBRYD_SANITIZE_ADDRESS AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(cybryd_luau_engine PRIVATE -fno-sanitize=float-cast-overflow,signed-integer-overflow,shift)
endif()
