# The DirectML and CPU versions export the same onnxruntime.dll filename.
# Keep the GPU provider and its matching redistributables next to its own process.
set(_dml_ort_dir "${CMAKE_BINARY_DIR}/_deps/stack-ort-directml-${_ort_version}")
set(_directml_version "1.15.4")
set(_directml_dir "${CMAKE_BINARY_DIR}/_deps/stack-directml-${_directml_version}")
stack_extract_denoise_package("Microsoft.ML.OnnxRuntime.DirectML" "${_ort_version}"
    "57e9f11b73437bef7a309496135d4c1f96b1a8e9ddba60013fa27bfc1d788681" "${_dml_ort_dir}"
    "build/native/include/*" "${_ort_bin}/*" "LICENSE" "ThirdPartyNotices.txt")
stack_extract_denoise_package("Microsoft.AI.DirectML" "${_directml_version}"
    "4e7cb7ddce8cf837a7a75dc029209b520ca0101470fcdf275c1f49736a3615b9" "${_directml_dir}"
    "bin/${_ort_arch}-win/DirectML.dll" "include/DirectML.h" "LICENSE.txt" "LICENSE-CODE.txt" "ThirdPartyNotices.txt")

set(_gpu_host_dir "${STACK_DEPLOY_DIR}/Stack/App/Tools/GpuModelService")
add_executable(StackGpuDenoiseHost "${CMAKE_CURRENT_SOURCE_DIR}/tools/denoise/StackDenoiseHost.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/denoise/DirectMlDevice.cpp")
set_target_properties(StackGpuDenoiseHost PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${_gpu_host_dir}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_gpu_host_dir}" RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_gpu_host_dir}")
target_compile_definitions(StackGpuDenoiseHost PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN STACK_DENOISE_DIRECTML=1)
target_include_directories(StackGpuDenoiseHost PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${_dml_ort_dir}/build/native/include" "${_directml_dir}/include")
target_link_libraries(StackGpuDenoiseHost PRIVATE "${_dml_ort_dir}/${_ort_bin}/onnxruntime.lib" dxgi d3d12)
add_dependencies(StackBurst StackGpuDenoiseHost)
add_dependencies(${PROJECT_NAME} StackGpuDenoiseHost)
set(_gpu_notices "$<TARGET_FILE_DIR:StackGpuDenoiseHost>/Notices")
add_custom_command(TARGET StackGpuDenoiseHost POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dml_ort_dir}/${_ort_bin}/onnxruntime.dll"
        "${_dml_ort_dir}/${_ort_bin}/onnxruntime_providers_shared.dll" "${_directml_dir}/bin/${_ort_arch}-win/DirectML.dll"
        ${_denoise_crt} "$<TARGET_FILE_DIR:StackGpuDenoiseHost>"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_gpu_notices}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dml_ort_dir}/LICENSE" "${_gpu_notices}/ONNXRuntime-MIT.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dml_ort_dir}/ThirdPartyNotices.txt" "${_gpu_notices}/ONNXRuntime-ThirdPartyNotices.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_directml_dir}/LICENSE.txt" "${_gpu_notices}/DirectML-License.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_directml_dir}/LICENSE-CODE.txt" "${_gpu_notices}/DirectML-Code-License.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_directml_dir}/ThirdPartyNotices.txt" "${_gpu_notices}/DirectML-ThirdPartyNotices.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/legal/third_party/MSVC-Redistributable-Notice.txt" "${_gpu_notices}/MSVC-Redistributable-Notice.txt"
    VERBATIM)
