# CyBryd - copies the deployable files of a .NET Mono runtime pack (runtimes/android-<abi>) into one directory:
# native/*.so and *.dll, lib/<TFM>/*.dll, and the pack's LICENSE.TXT and THIRD-PARTY-NOTICES.TXT (to ship with
# them). A script (cmake -P) rather than one copy command: the file list is too long for a Windows command line.
#
#   cmake -DPACK=<runtimes/android-arm64> -DOUT=<dir> -DTFM=<net9.0> -P CyBrydStageMono.cmake
if(NOT PACK OR NOT OUT OR NOT TFM)
    message(FATAL_ERROR "CyBrydStageMono.cmake: PACK, OUT and TFM are required")
endif()
file(GLOB _files "${PACK}/native/*.so" "${PACK}/native/*.dll" "${PACK}/lib/${TFM}/*.dll")
if(NOT _files)
    message(FATAL_ERROR "CyBrydStageMono.cmake: no runtime file in ${PACK}")
endif()
get_filename_component(_root "${PACK}/../.." ABSOLUTE)
file(GLOB _notices "${_root}/LICENSE.TXT" "${_root}/THIRD-PARTY-NOTICES.TXT")
list(APPEND _files ${_notices})
file(MAKE_DIRECTORY "${OUT}")
file(COPY ${_files} DESTINATION "${OUT}")
