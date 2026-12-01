# Both products start the model host only for a requested denoise job.
target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/OnlineDenoise/Inference.cpp")
option(STACK_BUILD_RGB_DENOISE_HOST "Ship the runtime helpers for downloadable RGB denoisers" ON)
if(NOT WIN32 OR NOT STACK_BUILD_RGB_DENOISE_HOST OR STACK_BUILD_BURST_DIAGNOSTICS)
    return()
endif()

set(_ort_version "1.24.4")
set(_ort_sha "4b978d5065b85e7004b6c6f60ca494bd978fbe6836cbf0a0b52d82b61ab99638")
set(_ort_dir "${CMAKE_BINARY_DIR}/_deps/stack-ort-${_ort_version}")
if(CMAKE_GENERATOR_PLATFORM MATCHES "^[Aa][Rr][Mm]64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|aarch64)$")
    set(_ort_arch arm64)
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_ort_arch x64)
else()
    message(FATAL_ERROR "The downloadable RGB model host requires a 64-bit Windows target.")
endif()
set(_ort_bin "runtimes/win-${_ort_arch}/native")
function(stack_extract_denoise_package id version sha destination)
    set(stamp "${destination}/${sha}-${_ort_arch}.verified")
    if(EXISTS "${stamp}")
        return()
    endif()
    string(TOLOWER "${id}" package_id)
    set(file_name "${package_id}.${version}.nupkg")
    set(cache "${CMAKE_CURRENT_SOURCE_DIR}/_workspace/deps/nuget/${id}/${version}")
    set(archive "${cache}/${file_name}")
    file(MAKE_DIRECTORY "${cache}" "${destination}")
    file(LOCK "${cache}/acquire.lock" GUARD FUNCTION TIMEOUT 300)
    set(actual_sha "")
    if(EXISTS "${archive}")
        file(SHA256 "${archive}" actual_sha)
    endif()
    if(NOT actual_sha STREQUAL sha)
        file(DOWNLOAD "https://api.nuget.org/v3-flatcontainer/${package_id}/${version}/${file_name}"
            "${archive}.part" EXPECTED_HASH SHA256=${sha} TLS_VERIFY ON SHOW_PROGRESS)
        file(RENAME "${archive}.part" "${archive}")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${destination}" PATTERNS ${ARGN})
    file(WRITE "${stamp}" "${sha}\n")
endfunction()
stack_extract_denoise_package("Microsoft.ML.OnnxRuntime" "${_ort_version}" "${_ort_sha}" "${_ort_dir}"
    "build/native/include/*" "${_ort_bin}/*" "LICENSE" "ThirdPartyNotices.txt")
set(_host_dir "${STACK_DEPLOY_DIR}/Stack/App/Tools/ModelService")
add_executable(StackDenoiseHost "${CMAKE_CURRENT_SOURCE_DIR}/tools/denoise/StackDenoiseHost.cpp")
set_target_properties(StackDenoiseHost PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${_host_dir}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_host_dir}" RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_host_dir}")
target_compile_definitions(StackDenoiseHost PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(StackDenoiseHost PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${_ort_dir}/build/native/include")
target_link_libraries(StackDenoiseHost PRIVATE "${_ort_dir}/${_ort_bin}/onnxruntime.lib")
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/OnlineDenoise/Inference.cpp" APPEND
    PROPERTY COMPILE_DEFINITIONS STACK_PUBLIC_DENOISE_HOST=1)
add_dependencies(${PROJECT_NAME} StackDenoiseHost)
add_dependencies(StackBurst StackDenoiseHost)

# Microsoft's native CPU DLL imports the VC14 CRT even though Stack uses /MT.
# Use the release redist folder from the active toolchain, never System32.
set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
include(InstallRequiredSystemLibraries)
set(_denoise_crt "")
foreach(_crt_name IN ITEMS msvcp140.dll msvcp140_1.dll vcruntime140.dll vcruntime140_1.dll)
    set(_matched "")
    foreach(_file IN LISTS CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
        cmake_path(GET _file FILENAME _filename)
        if(_filename STREQUAL _crt_name)
            set(_matched "${_file}")
            break()
        endif()
    endforeach()
    if(NOT _matched)
        message(FATAL_ERROR "Could not locate ${_crt_name} in the Visual C++ release redistributables for ${_ort_arch}.")
    endif()
    list(APPEND _denoise_crt "${_matched}")
endforeach()
# Keep optional runtime notices with the files they describe. A Burst-only
# build refreshes the shared Legal/ThirdParty directory independently.
set(_notices "$<TARGET_FILE_DIR:StackDenoiseHost>/Notices")
add_custom_command(TARGET StackDenoiseHost POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_ort_dir}/${_ort_bin}/onnxruntime.dll" ${_denoise_crt} "$<TARGET_FILE_DIR:StackDenoiseHost>"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_notices}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_ort_dir}/LICENSE" "${_notices}/ONNXRuntime-MIT.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_ort_dir}/ThirdPartyNotices.txt" "${_notices}/ONNXRuntime-ThirdPartyNotices.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/legal/third_party/MSVC-Redistributable-Notice.txt" "${_notices}/MSVC-Redistributable-Notice.txt"
    VERBATIM)
include("${CMAKE_CURRENT_LIST_DIR}/StackGpuDenoise.cmake")
