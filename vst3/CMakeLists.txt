cmake_minimum_required(VERSION 3.25)
project(GrandAster VERSION 0.1.0 LANGUAGES C CXX)
option(ASTER_LOW_LATENCY "Use the shorter live performance queue" OFF)
option(ASTER_PORTABLE "Use the portable renderer for local checks on macOS" OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(ASTER_PORTABLE ON)
    set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
    # CMake selects the cross-toolchain. The SDK would pass this prefix
    # as a filename to the strip utility.
    unset(ENV{CROSS_COMPILE})
endif()
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_MODULE_INFO OFF CACHE BOOL "" FORCE)
set(SMTG_USE_STATIC_CRT ON CACHE BOOL "" FORCE)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
add_subdirectory("${SDK}" sdk)
set(SDK_ROOT "${SDK}")
set(public_sdk_SOURCE_DIR "${SDK}/public.sdk")
set(root "${CMAKE_CURRENT_SOURCE_DIR}/..")
if(WIN32)
    set(instrument "${root}/build/windows-source")
else()
    set(instrument "${root}")
endif()
smtg_add_vst3plugin(GrandAster "${instrument}/vst3/plugin.cpp" "${instrument}/native/engine.cpp")
target_compile_definitions(GrandAster PRIVATE ASTER_VST)
target_compile_features(GrandAster PRIVATE cxx_std_20)
target_include_directories(GrandAster PRIVATE "${instrument}/native" "${instrument}/plugin")
target_link_libraries(GrandAster PRIVATE sdk)
if(WIN32)
    target_include_directories(GrandAster PRIVATE "${EIGEN}")
    target_compile_definitions(GrandAster PRIVATE NOMINMAX EIGEN_MPL2_ONLY EIGEN_DONT_PARALLELIZE)
    set_source_files_properties("${instrument}/native/engine.cpp" PROPERTIES COMPILE_OPTIONS "/arch:AVX2;/fp:fast;/bigobj")
    target_link_libraries(GrandAster PRIVATE "${root}/build/windows-cargo/release/aster_live_source.lib"
        bcrypt synchronization ws2_32 userenv ntdll advapi32)
elseif(ASTER_PORTABLE)
    find_package(Eigen3 3.4 REQUIRED NO_MODULE)
    find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
    find_package(Threads REQUIRED)
    set(ASTER_RUST_LIBRARY "${root}/build/linux-cargo/release/libaster_live_source.a"
        CACHE FILEPATH "Portable Rust static library")
    target_compile_definitions(GrandAster PRIVATE ASTER_PORTABLE EIGEN_MPL2_ONLY EIGEN_DONT_PARALLELIZE)
    set_source_files_properties("${instrument}/native/engine.cpp" PROPERTIES COMPILE_OPTIONS "-ffast-math")
    target_link_libraries(GrandAster PRIVATE "${ASTER_RUST_LIBRARY}" Eigen3::Eigen OpenSSL::Crypto
        Threads::Threads ${CMAKE_DL_LIBS})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        if(CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
            # Only the specialized translation unit may emit AVX2 instructions.
            set(stage "${CMAKE_CURRENT_BINARY_DIR}/x86")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/windows/source.sha256")
            set(linux_dir "${CMAKE_CURRENT_SOURCE_DIR}/linux")
            set(windows_dir "${CMAKE_CURRENT_SOURCE_DIR}/windows")
            file(STRINGS "${windows_dir}/source.sha256" inputs)
            set(deps "")
            foreach(line IN LISTS inputs)
                string(SUBSTRING "${line}" 66 -1 path)
                list(APPEND deps "${root}/${path}")
            endforeach()
            add_custom_command(OUTPUT "${stage}/ready"
                COMMAND "${CMAKE_COMMAND}" "-Dstage=${stage}" -P "${linux_dir}/prepare.cmake"
                COMMAND "${CMAKE_COMMAND}" -E touch "${stage}/ready"
                DEPENDS ${deps} "${windows_dir}/prepare.cmake" "${windows_dir}/source.sha256"
                    "${windows_dir}/qualified-source.patch" "${linux_dir}/prepare.cmake"
                    "${linux_dir}/platform.patch"
                VERBATIM)
            target_sources(GrandAster PRIVATE "${linux_dir}/avx2.cpp" "${stage}/ready")
            target_include_directories(GrandAster PRIVATE "${linux_dir}" "${CMAKE_CURRENT_BINARY_DIR}")
            target_compile_definitions(GrandAster PRIVATE ASTER_LINUX_DISPATCH)
            set_source_files_properties("${linux_dir}/avx2.cpp" PROPERTIES
                COMPILE_OPTIONS "-mavx2;-mfma;-ffast-math" COMPILE_DEFINITIONS ASTER_AVX2
                OBJECT_DEPENDS "${stage}/ready")
        endif()
        # A host loads several VST3s into one process. Export just the VST3 entry points.
        set(exports "${CMAKE_CURRENT_SOURCE_DIR}/linux.exports")
        target_link_options(GrandAster PRIVATE "LINKER:--version-script=${exports}" "LINKER:-z,defs")
        set_property(TARGET GrandAster APPEND PROPERTY LINK_DEPENDS "${exports}")
        target_link_libraries(GrandAster PRIVATE m rt util)
        set_target_properties(GrandAster PROPERTIES SKIP_BUILD_RPATH TRUE)
    endif()
elseif(APPLE)
    target_compile_options(GrandAster PRIVATE -mcpu=apple-m1 -Wno-deprecated-declarations)
    set_source_files_properties("${instrument}/native/engine.cpp" PROPERTIES COMPILE_OPTIONS "-ffast-math" COMPILE_DEFINITIONS PERIODIC)
    target_link_libraries(GrandAster PRIVATE "${root}/source/target/release/libaster_live_source.a" "-framework Accelerate")
    smtg_target_set_bundle(GrandAster BUNDLE_IDENTIFIER "io.github.avrutskiy.GrandAster.vst3" COMPANY_NAME "Avrutskiy")
    # The SDK sets these on Xcode targets only. Also populate Ninja builds.
    set_target_properties(GrandAster PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.avrutskiy.GrandAster.vst3"
        MACOSX_BUNDLE_BUNDLE_NAME "Grand Aster"
        MACOSX_BUNDLE_BUNDLE_VERSION "261"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "0.1.0")
endif()
get_target_property(bundle GrandAster SMTG_PLUGIN_PACKAGE_PATH)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Use the target architecture in the bundle, even when cross-compiling.
    set_target_properties(GrandAster PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${bundle}/Contents/${CMAKE_SYSTEM_PROCESSOR}-linux")
endif()
set(resources "${bundle}/Contents/Resources")
file(GLOB bank "${root}/assets/*.bin")
add_custom_command(TARGET GrandAster POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${resources}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${bank} "${root}/LICENSE" "${root}/THIRD_PARTY.txt" "${root}/CREDITS.md" "${root}/DEMOS.md" "${resources}"
    COMMAND ${CMAKE_COMMAND} -E copy "${SDK}/LICENSE.txt" "${resources}/Steinberg-LICENSE.txt"
    VERBATIM)
if(WIN32)
    add_custom_command(TARGET GrandAster POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy "${EIGEN}/COPYING.MPL2" "${resources}/Eigen-MPL2.txt"
        COMMAND ${CMAKE_COMMAND} -E copy "${EIGEN}/COPYING.BSD" "${resources}/Eigen-BSD.txt" VERBATIM)
endif()

if(APPLE)
    set(loader "${public_sdk_SOURCE_DIR}/source/vst/hosting/module_mac.mm")
    set_source_files_properties("${loader}" PROPERTIES COMPILE_FLAGS "-fobjc-arc")
elseif(WIN32)
    set(loader "${public_sdk_SOURCE_DIR}/source/vst/hosting/module_win32.cpp")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(loader "${public_sdk_SOURCE_DIR}/source/vst/hosting/module_linux.cpp")
else()
    message(FATAL_ERROR "Grand Aster VST3 supports macOS, Windows and Linux")
endif()
add_executable(aster-check check.cpp "${loader}")
target_compile_features(aster-check PRIVATE cxx_std_17)
target_link_libraries(aster-check PRIVATE sdk_hosting)
if(ASTER_PORTABLE)
    target_compile_definitions(aster-check PRIVATE ASTER_PORTABLE)
    target_link_libraries(aster-check PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endif()
if(APPLE)
    target_link_libraries(aster-check PRIVATE "-framework Cocoa")
endif()
if(WIN32)
    target_compile_definitions(aster-check PRIVATE NOMINMAX)
    target_link_libraries(aster-check PRIVATE winmm)
endif()

if(ASTER_LOW_LATENCY)
    target_compile_definitions(GrandAster PRIVATE ASTER_LOW_LATENCY=1)
    target_compile_definitions(aster-check PRIVATE ASTER_LOW_LATENCY=1)
endif()
