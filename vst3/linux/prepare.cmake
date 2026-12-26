# Reuse the hash-checked x86 DSP sources in a private build directory.
# Apply the Linux platform bindings only after verifying the original files.
include("${CMAKE_CURRENT_LIST_DIR}/../windows/prepare.cmake")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${stage_parent}"
        "${GIT_EXECUTABLE}" -c core.autocrlf=false apply --no-index --whitespace=nowarn
        "${CMAKE_CURRENT_LIST_DIR}/platform.patch"
    WORKING_DIRECTORY "${stage}" COMMAND_ERROR_IS_FATAL ANY)

# The remaining platform guards in these files select the x86 algorithms.
# Never define _WIN32 for Linux system headers or for Eigen.
foreach(name engine.cpp mechanics.hpp convolve.hpp win_pickup.hpp win_projection.hpp forceblock.hpp)
    set(file "${stage}/native/${name}")
    file(READ "${file}" code)
    string(REPLACE "_WIN32" "ASTER_AVX2" code "${code}")
    string(REPLACE "__forceinline" "inline __attribute__((always_inline))" code "${code}")
    file(WRITE "${file}" "${code}")
endforeach()
