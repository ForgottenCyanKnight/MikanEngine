# Compile the pinned FidelityFX SDK's FP32 HDR shader set with host tools.
# Upstream's permutation compiler is Windows-only.
function(mikan_add_portable_fsr2 target root)
    set(api "${root}/dependencies/FidelityFX-FSR2/src/ffx-fsr2-api")
    if(NOT EXISTS "${api}/ffx_fsr2.cpp")
        message(FATAL_ERROR "Initialize dependencies/FidelityFX-FSR2 before enabling FSR 2")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    if(ANDROID)
        find_program(fsr_shader_compiler NAMES glslc REQUIRED
            PATHS "${CMAKE_ANDROID_NDK}/shader-tools/${ANDROID_HOST_TAG}"
                  "${CMAKE_ANDROID_NDK}/shader-tools/linux-x86_64"
                  "${CMAKE_ANDROID_NDK}/shader-tools/darwin-x86_64"
                  "${CMAKE_ANDROID_NDK}/shader-tools/windows-x86_64"
            NO_CMAKE_FIND_ROOT_PATH)
    else()
        find_program(fsr_shader_compiler NAMES glslangValidator glslc REQUIRED)
    endif()
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/fsr2")
    file(GLOB shader_inputs CONFIGURE_DEPENDS "${api}/shaders/*.glsl" "${api}/shaders/*.h")
    add_custom_command(
        OUTPUT "${generated}/Fsr2Shaders.cpp" "${generated}/Fsr2Vulkan.cpp"
        COMMAND "${Python3_EXECUTABLE}" "${root}/tools/build_fsr2_vk.py"
            --api "${api}" --compiler "${fsr_shader_compiler}" --output "${generated}"
        DEPENDS "${root}/tools/build_fsr2_vk.py" "${api}/vk/ffx_fsr2_vk.cpp" ${shader_inputs}
        VERBATIM)
    add_library(MikanFsr2Sdk STATIC "${api}/ffx_assert.cpp" "${api}/ffx_fsr2.cpp"
        "${generated}/Fsr2Shaders.cpp" "${generated}/Fsr2Vulkan.cpp")
    set_target_properties(MikanFsr2Sdk PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 17)
    target_compile_definitions(MikanFsr2Sdk PRIVATE FFX_GCC)
    target_include_directories(MikanFsr2Sdk PRIVATE "${api}" "${api}/vk"
        "${root}/dependencies/vulkan/include")
    target_compile_options(MikanFsr2Sdk PRIVATE -include "${root}/cmake/Fsr2PortableCompat.h")
    target_include_directories(${target} PRIVATE "${api}")
    target_compile_definitions(${target} PRIVATE MIKAN_ENABLE_RASTER_FSR2=1 FFX_GCC)
    target_link_libraries(${target} PRIVATE MikanFsr2Sdk)
endfunction()
