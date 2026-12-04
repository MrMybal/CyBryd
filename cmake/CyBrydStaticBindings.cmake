# CyBryd - static bindings in a CMake build.
#
# cybryd_add_static_bindings(<target>
#     GENERATOR <cybrydc target or executable path>   a cybrydc that knows the project's reflection (Cybrydc.h)
#     PROFILE <profile>                               the profile whose members get bindings
#     [NAME <name>]                                   base name of the files and symbols (<target>_static_bindings)
#     [LIBRARIES <library>...]                        only these libraries (default: the whole profile)
#     [OUTPUT_DIR <dir>]                              default: ${CMAKE_CURRENT_BINARY_DIR}/cybryd_static/<name>
#     [RUNTIME_PATH <dir>...])                        folders the generator needs on PATH (DLLs), Windows
#
# Runs `cybrydc codegen cpp.static` at build time, adds the generated .cpp to <target> and its folder to the include
# path. The program then calls `<name>_register(host)` (declared in `<name>.h`). Static bindings are chosen per
# target and per library: a game can bind `cy.math` statically and keep everything else dynamic.
#
# When cross-compiling, GENERATOR must be a cybrydc built for the build machine (an executable path).

function(cybryd_add_static_bindings target)
    cmake_parse_arguments(ARG "" "GENERATOR;PROFILE;NAME;OUTPUT_DIR" "LIBRARIES;RUNTIME_PATH" ${ARGN})
    if(NOT ARG_GENERATOR OR NOT ARG_PROFILE)
        message(FATAL_ERROR "cybryd_add_static_bindings(${target}): GENERATOR and PROFILE are required")
    endif()
    if(NOT ARG_NAME)
        set(ARG_NAME "${target}_static_bindings")
    endif()
    if(NOT ARG_OUTPUT_DIR)
        set(ARG_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/cybryd_static/${ARG_NAME}")
    endif()

    set(_depends)
    if(TARGET ${ARG_GENERATOR})
        set(_generator "$<TARGET_FILE:${ARG_GENERATOR}>")
        set(_depends ${ARG_GENERATOR})
    else()
        set(_generator "${ARG_GENERATOR}")
    endif()

    set(_libraries)
    foreach(_lib IN LISTS ARG_LIBRARIES)
        list(APPEND _libraries --library ${_lib})
    endforeach()

    # Windows: the DLLs the generator loads (shared CyBryd / CySokl / CySigyr, sanitizer runtime) must be on PATH.
    set(_launcher)
    if(WIN32 AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.25)
        set(_prepend "--modify$<SEMICOLON>PATH=path_list_prepend:")
        set(_mods)
        foreach(_dir IN LISTS ARG_RUNTIME_PATH CYBRYD_CLANG_RT_DIR)
            if(_dir)
                string(APPEND _mods "${_prepend}${_dir}$<SEMICOLON>")
            endif()
        endforeach()
        if(TARGET ${ARG_GENERATOR} AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.27)
            set(_dll_dirs "$<TARGET_RUNTIME_DLL_DIRS:${ARG_GENERATOR}>")
            string(APPEND _mods "$<$<BOOL:${_dll_dirs}>:${_prepend}$<JOIN:${_dll_dirs},$<SEMICOLON>${_prepend}>>")
        endif()
        set(_launcher "${CMAKE_COMMAND}" -E env "${_mods}" --)
    endif()

    set(_outputs "${ARG_OUTPUT_DIR}/${ARG_NAME}.h" "${ARG_OUTPUT_DIR}/${ARG_NAME}.cpp")
    add_custom_command(
        OUTPUT ${_outputs}
        COMMAND ${_launcher} "${_generator}" codegen cpp.static --profile "${ARG_PROFILE}" --name "${ARG_NAME}"
                --out "${ARG_OUTPUT_DIR}" ${_libraries}
        DEPENDS ${_depends}
        COMMENT "cybrydc: static bindings ${ARG_NAME} (profile ${ARG_PROFILE})"
        COMMAND_EXPAND_LISTS
        VERBATIM)
    target_sources(${target} PRIVATE ${_outputs})
    target_include_directories(${target} PRIVATE "${ARG_OUTPUT_DIR}")
endfunction()
