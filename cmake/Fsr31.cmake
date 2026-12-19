# Portable, upscaling and frame generation, FSR 3.1.4. Build separately from FSR 2 because
# AMD changed both the host ABI and the Vulkan permutation metadata.
function(mikan_add_fsr31 target root)
    set(sdk "${root}/dependencies/FidelityFX-FSR31/sdk")
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/fsr31")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    if(ANDROID)
        find_program(fsr31_compiler NAMES glslc REQUIRED PATHS
            "${CMAKE_ANDROID_NDK}/shader-tools/${ANDROID_HOST_TAG}"
            "${CMAKE_ANDROID_NDK}/shader-tools/linux-x86_64"
            "${CMAKE_ANDROID_NDK}/shader-tools/darwin-x86_64"
            "${CMAKE_ANDROID_NDK}/shader-tools/windows-x86_64" NO_CMAKE_FIND_ROOT_PATH)
    else()
        find_program(fsr31_compiler NAMES glslangValidator glslc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
    endif()
    file(GLOB_RECURSE inputs CONFIGURE_DEPENDS "${sdk}/include/FidelityFX/gpu/*.h"
        "${sdk}/src/backends/vk/shaders/*/*.glsl")
    add_custom_command(OUTPUT "${generated}/Fsr31Shaders.cpp"
        COMMAND "${Python3_EXECUTABLE}" -B "${root}/tools/build_fsr31_vk.py"
            --sdk "${sdk}" --compiler "${fsr31_compiler}" --output "${generated}"
        DEPENDS "${root}/tools/build_fsr31_vk.py" "${root}/tools/build_fsr2_vk.py" ${inputs} VERBATIM)
    add_library(MikanFsr31Sdk STATIC
        "${sdk}/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp"
        "${sdk}/src/components/frameinterpolation/ffx_frameinterpolation.cpp"
        "${sdk}/src/components/opticalflow/ffx_opticalflow.cpp"
        "${sdk}/src/backends/vk/ffx_vk.cpp"
        "${sdk}/src/shared/ffx_assert.cpp" "${sdk}/src/shared/ffx_object_management.cpp"
        "${sdk}/src/shared/ffx_message.cpp" "${sdk}/src/shared/ffx_breadcrumbs_list.cpp"
        "${generated}/Fsr31Shaders.cpp" "${root}/src/Rendering/Denoising/Fsr31Backend.cpp")
    set_target_properties(MikanFsr31Sdk PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 17)
    target_include_directories(MikanFsr31Sdk PRIVATE "${sdk}/include" "${sdk}/src/backends/shared"
        "${sdk}/src/shared" "${root}/dependencies/vulkan/include")
    if(MSVC)
        target_compile_options(MikanFsr31Sdk PRIVATE "/FI${root}/cmake/Fsr31Compat.h")
        target_compile_definitions(MikanFsr31Sdk PRIVATE NOMINMAX)
    else()
        target_compile_options(MikanFsr31Sdk PRIVATE -include "${root}/cmake/Fsr31Compat.h")
        target_compile_definitions(MikanFsr31Sdk PRIVATE FFX_GCC)
    endif()
    set_property(SOURCE "${root}/src/Rendering/Denoising/Fsr2Raster.cpp"
        APPEND PROPERTY COMPILE_DEFINITIONS MIKAN_ENABLE_FSR31=1)
    target_link_libraries(${target} PRIVATE MikanFsr31Sdk)
endfunction()
