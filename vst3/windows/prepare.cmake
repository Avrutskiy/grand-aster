cmake_minimum_required(VERSION 3.25)
find_package(Git REQUIRED)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(NOT DEFINED stage)
    set(stage "${root}/build/windows-source")
endif()
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/source.sha256" inputs)
foreach(line IN LISTS inputs)
    string(SUBSTRING "${line}" 66 -1 path)
    get_filename_component(parent "${stage}/${path}" DIRECTORY)
    file(MAKE_DIRECTORY "${parent}")
    file(COPY_FILE "${root}/${path}" "${stage}/${path}" ONLY_IF_DIFFERENT)
endforeach()
# Resolve patch paths relative to the build directory, including in a source
# download without .git. The shared checkout is never modified.
get_filename_component(stage_parent "${stage}" DIRECTORY)
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${stage_parent}"
        "${GIT_EXECUTABLE}" -c core.autocrlf=false apply --no-index --whitespace=nowarn "${CMAKE_CURRENT_LIST_DIR}/qualified-source.patch"
    WORKING_DIRECTORY "${stage}" COMMAND_ERROR_IS_FATAL ANY)
foreach(line IN LISTS inputs)
    string(SUBSTRING "${line}" 0 64 expected)
    string(SUBSTRING "${line}" 66 -1 path)
    file(SHA256 "${stage}/${path}" actual)
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "Windows qualification hash mismatch: ${path}")
    endif()
endforeach()
message(STATUS "Verified the Windows render sources in ${stage}")
