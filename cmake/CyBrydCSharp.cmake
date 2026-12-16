# CyBryd - C# runtime (CYBRYD_WITH_CSHARP): the managed assemblies, built with the .NET SDK.
#
#   CyBryd.dll            the C# scripts' API and the bridge the native runtime hosts (the .NET version of the SDK
#                         that builds it, 8 or later; CoreCLR or Mono)
#   CyBryd.Compiler.dll   C# sources to assemblies with the SDK's Roslyn (desktop and editor only)
#
# Both go to <build>/csharp (CYBRYD_CSHARP_OUTPUT_DIR), with CyBryd.runtimeconfig.json; the runtime finds them there
# (beside the executables of the build tree) or in <bindir>/csharp once installed. Building them needs the .NET 8
# SDK or later (`dotnet`); running C# scripts needs a .NET runtime of that SDK's version or later (desktop) or the
# Mono runtime pack of that version (Android).

set(CYBRYD_DOTNET "" CACHE FILEPATH "The dotnet command of a .NET 8 (or later) SDK, to build the C# assemblies")
if(NOT CYBRYD_DOTNET)
    set(_cybryd_dotnet_hints "$ENV{DOTNET_ROOT}")
    if(CMAKE_HOST_WIN32)
        list(APPEND _cybryd_dotnet_hints "$ENV{ProgramW6432}/dotnet" "$ENV{ProgramFiles}/dotnet")
    else()
        list(APPEND _cybryd_dotnet_hints /usr/share/dotnet /usr/lib/dotnet /usr/local/share/dotnet "$ENV{HOME}/.dotnet")
    endif()
    find_program(_cybryd_dotnet_found dotnet HINTS ${_cybryd_dotnet_hints} NO_CACHE)
    if(_cybryd_dotnet_found)
        set(CYBRYD_DOTNET "${_cybryd_dotnet_found}" CACHE FILEPATH "" FORCE)
    endif()
endif()
if(NOT CYBRYD_DOTNET)
    message(FATAL_ERROR "CYBRYD_WITH_CSHARP: dotnet not found (install the .NET 8 SDK or later, or set CYBRYD_DOTNET)")
endif()
execute_process(COMMAND "${CYBRYD_DOTNET}" --list-sdks OUTPUT_VARIABLE _cybryd_dotnet_sdks
                RESULT_VARIABLE _cybryd_dotnet_rc ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
set(_cybryd_dotnet_sdk_ok OFF)
string(REPLACE "\n" ";" _cybryd_dotnet_sdk_lines "${_cybryd_dotnet_sdks}")
foreach(_line IN LISTS _cybryd_dotnet_sdk_lines)
    if(_line MATCHES "^([0-9]+)\\.")
        if(CMAKE_MATCH_1 GREATER_EQUAL 8)
            set(_cybryd_dotnet_sdk_ok ON)
        endif()
    endif()
endforeach()
if(NOT _cybryd_dotnet_rc EQUAL 0 OR NOT _cybryd_dotnet_sdk_ok)
    message(FATAL_ERROR "CYBRYD_WITH_CSHARP: ${CYBRYD_DOTNET} has no .NET 8 SDK or later (dotnet --list-sdks)")
endif()
# The SDK that builds the assemblies (a global.json may choose it): they target its .NET version.
execute_process(COMMAND "${CYBRYD_DOTNET}" --version
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src/csharp/managed"
                OUTPUT_VARIABLE _cybryd_dotnet_sdk RESULT_VARIABLE _cybryd_dotnet_rc ERROR_QUIET
                OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT _cybryd_dotnet_rc EQUAL 0 OR NOT _cybryd_dotnet_sdk MATCHES "^([0-9]+)\\.")
    message(FATAL_ERROR "CYBRYD_WITH_CSHARP: cannot tell the version of the .NET SDK (${CYBRYD_DOTNET} --version)")
endif()
set(CYBRYD_CSHARP_DOTNET_MAJOR ${CMAKE_MATCH_1})
if(CYBRYD_CSHARP_DOTNET_MAJOR LESS 8)
    message(FATAL_ERROR "CYBRYD_WITH_CSHARP: the .NET SDK chosen here is ${_cybryd_dotnet_sdk}; 8 or later is needed")
endif()
message(STATUS "CyBryd C#: ${CYBRYD_DOTNET} (SDK ${_cybryd_dotnet_sdk}, net${CYBRYD_CSHARP_DOTNET_MAJOR}.0)")

set(CYBRYD_CSHARP_OUTPUT_DIR "${CMAKE_BINARY_DIR}/csharp")
set(_cybryd_cs_dir "${CMAKE_CURRENT_SOURCE_DIR}/src/csharp/managed")
file(GLOB _cybryd_cs_sources CONFIGURE_DEPENDS
     "${_cybryd_cs_dir}/CyBryd/*.cs" "${_cybryd_cs_dir}/CyBryd/*.csproj"
     "${_cybryd_cs_dir}/CyBryd.Compiler/*.cs" "${_cybryd_cs_dir}/CyBryd.Compiler/*.csproj")
set(_cybryd_cs_outputs
    "${CYBRYD_CSHARP_OUTPUT_DIR}/CyBryd.dll"
    "${CYBRYD_CSHARP_OUTPUT_DIR}/CyBryd.runtimeconfig.json"
    "${CYBRYD_CSHARP_OUTPUT_DIR}/CyBryd.Compiler.dll")
# One build of the compiler project builds both (CyBryd is its project reference). Intermediate files stay in the
# build tree (--artifacts-path); the telemetry and first-run banner are off.
add_custom_command(
    OUTPUT ${_cybryd_cs_outputs}
    COMMAND ${CMAKE_COMMAND} -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 DOTNET_SKIP_FIRST_TIME_EXPERIENCE=1
            "${CYBRYD_DOTNET}" build "${_cybryd_cs_dir}/CyBryd.Compiler/CyBryd.Compiler.csproj"
            -c Release -nologo -v:q
            -o "${CYBRYD_CSHARP_OUTPUT_DIR}"
            --artifacts-path "${CMAKE_BINARY_DIR}/csharp-obj"
    COMMAND ${CMAKE_COMMAND} -E touch ${_cybryd_cs_outputs}
    DEPENDS ${_cybryd_cs_sources}
    COMMENT "Building the C# assemblies (CyBryd.dll, CyBryd.Compiler.dll) with dotnet"
    VERBATIM)
add_custom_target(cybryd_csharp_managed ALL DEPENDS ${_cybryd_cs_outputs})

# Android: the Mono runtime of the runtime pack of the SDK's .NET version, staged into <build>/csharp/runtime (deployed with the
# application: the runtime looks for it in <managed dir>/runtime). Installed with the .NET SDK's Android workload.
if(ANDROID)
    set(CYBRYD_CSHARP_MONO_PACK "" CACHE PATH
        "Android: runtimes/android-<abi> of the Mono runtime pack of the SDK's .NET version (Microsoft.NETCore.App.Runtime.Mono.android-<abi>)")
    set(_cybryd_rid_arm64-v8a android-arm64)
    set(_cybryd_rid_armeabi-v7a android-arm)
    set(_cybryd_rid_x86_64 android-x64)
    set(_cybryd_rid_x86 android-x86)
    set(_cybryd_rid "${_cybryd_rid_${ANDROID_ABI}}")
    if(NOT CYBRYD_CSHARP_MONO_PACK AND _cybryd_rid)
        get_filename_component(_cybryd_dotnet_dir "${CYBRYD_DOTNET}" REALPATH)
        get_filename_component(_cybryd_dotnet_dir "${_cybryd_dotnet_dir}" DIRECTORY)
        file(GLOB _cybryd_mono_packs
             "${_cybryd_dotnet_dir}/packs/Microsoft.NETCore.App.Runtime.Mono.${_cybryd_rid}/${CYBRYD_CSHARP_DOTNET_MAJOR}.*")
        if(_cybryd_mono_packs)
            list(SORT _cybryd_mono_packs COMPARE NATURAL ORDER DESCENDING)
            list(GET _cybryd_mono_packs 0 _cybryd_mono_pack)
            set(CYBRYD_CSHARP_MONO_PACK "${_cybryd_mono_pack}/runtimes/${_cybryd_rid}" CACHE PATH "" FORCE)
        endif()
    endif()
    if(NOT EXISTS "${CYBRYD_CSHARP_MONO_PACK}/native/libmonosgen-2.0.so")
        message(FATAL_ERROR "CYBRYD_WITH_CSHARP on Android: the .NET ${CYBRYD_CSHARP_DOTNET_MAJOR} Mono runtime pack for ${ANDROID_ABI} was not found "
                            "(`dotnet workload install android`, or set CYBRYD_CSHARP_MONO_PACK)")
    endif()
    message(STATUS "CyBryd C#: Mono runtime pack ${CYBRYD_CSHARP_MONO_PACK}")
    file(GLOB _cybryd_mono_files
         "${CYBRYD_CSHARP_MONO_PACK}/native/*.so" "${CYBRYD_CSHARP_MONO_PACK}/native/*.dll"
         "${CYBRYD_CSHARP_MONO_PACK}/lib/net${CYBRYD_CSHARP_DOTNET_MAJOR}.0/*.dll")
    set(_cybryd_mono_stamp "${CYBRYD_CSHARP_OUTPUT_DIR}/runtime/.staged")
    add_custom_command(
        OUTPUT "${_cybryd_mono_stamp}"
        COMMAND ${CMAKE_COMMAND} -DPACK=${CYBRYD_CSHARP_MONO_PACK} -DOUT=${CYBRYD_CSHARP_OUTPUT_DIR}/runtime
                -DTFM=net${CYBRYD_CSHARP_DOTNET_MAJOR}.0
                -P "${CMAKE_CURRENT_LIST_DIR}/CyBrydStageMono.cmake"
        COMMAND ${CMAKE_COMMAND} -E touch "${_cybryd_mono_stamp}"
        DEPENDS ${_cybryd_mono_files} "${CMAKE_CURRENT_LIST_DIR}/CyBrydStageMono.cmake"
        COMMENT "Staging the Mono runtime pack into csharp/runtime"
        VERBATIM)
    add_custom_target(cybryd_csharp_mono_runtime ALL DEPENDS "${_cybryd_mono_stamp}")
    add_dependencies(cybryd_csharp_managed cybryd_csharp_mono_runtime)
endif()
