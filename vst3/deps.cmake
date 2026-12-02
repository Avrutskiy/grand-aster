cmake_minimum_required(VERSION 3.25)
find_package(Git REQUIRED)
set(base "${CMAKE_CURRENT_LIST_DIR}/../build")
file(MAKE_DIRECTORY "${base}")
function(checkout name url tag commit)
    set(dir "${base}/${name}")
    if(NOT EXISTS "${dir}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" clone --depth 1 --branch "${tag}" "${url}" "${dir}"
                        COMMAND_ERROR_IS_FATAL ANY)
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${dir}" rev-parse HEAD
                    OUTPUT_VARIABLE actual OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    if(NOT actual STREQUAL commit)
        message(FATAL_ERROR "Unexpected revision of ${name}. Use a clean build directory.")
    endif()
endfunction()
checkout(sdk https://github.com/steinbergmedia/vst3sdk v3.8.1_build_84
         3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96)
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${base}/sdk" submodule update --init --depth 1
                base cmake pluginterfaces public.sdk COMMAND_ERROR_IS_FATAL ANY)
if(WIN32)
    checkout(eigen https://gitlab.com/libeigen/eigen.git 3.4.0
             3147391d946bb4b6c68edd901f2add6ac1f31f8c)
endif()
