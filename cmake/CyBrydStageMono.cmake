# CyBryd - copies the deployable files of a .NET Mono runtime pack (runtimes/android-<abi>) into one directory:
# native/*.so and *.dll, lib/net8.0/*.dll, and the pack's LICENSE.TXT and THIRD-PARTY-NOTICES.TXT (to ship with
# them). A script (cmake -P) rather than one copy command: the file list is too long for a Windows command line.
#
#   cmake -DPACK=<runtimes/android-arm64> -DOUT=<dir> -P CyBrydStageMono.cmake
if(NOT PACK OR NOT OUT)
    message(FATAL_ERROR "CyBrydStageMono.cmake: PACK and OUT are required")
endif()
file(GLOB _files "${PACK}/native/*.so" "${PACK}/native/*.dll" "${PACK}/lib/net8.0/*.dll")
if(NOT _files)
    message(FATAL_ERROR "CyBrydStageMono.cmake: no runtime file in ${PACK}")
endif()
get_filename_component(_root "${PACK}/../.." ABSOLUTE)
file(GLOB _notices "${_root}/LICENSE.TXT" "${_root}/THIRD-PARTY-NOTICES.TXT")
list(APPEND _files ${_notices})
file(MAKE_DIRECTORY "${OUT}")
file(COPY ${_files} DESTINATION "${OUT}")
