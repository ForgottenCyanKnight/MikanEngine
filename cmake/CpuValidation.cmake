# Real runtime sources; no replacement physics, renderer stubs or GPU libraries.
include(CTest)
option(MIKAN_SOFTWARE_VULKAN "Build the SDL/Vulkan geometry-only validation host" OFF)
find_package(Threads REQUIRED)
foreach(_dependency JoltPhysics/Jolt/Jolt.h glm/glm/glm.hpp box2d/include/box2d/box2d.h SDL3/CMakeLists.txt vulkan/include/vulkan/vulkan.h)
    if(NOT EXISTS "${PROJECT_SOURCE_DIR}/dependencies/${_dependency}")
        message(FATAL_ERROR "Missing ${_dependency}. Run: git submodule update --init --depth 1 dependencies/JoltPhysics dependencies/glm dependencies/box2d dependencies/SDL3 dependencies/vulkan")
    endif()
endforeach()

add_library(MikanCpuHeaders INTERFACE)
target_include_directories(MikanCpuHeaders INTERFACE
    "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/dependencies"
    "${PROJECT_SOURCE_DIR}/dependencies/glm" "${PROJECT_SOURCE_DIR}/dependencies/glm/glm"
    "${PROJECT_SOURCE_DIR}/dependencies/vulkan/include"
    "${PROJECT_SOURCE_DIR}/dependencies/imgui")

set(JOLT_COMPILE_DEFINITIONS JPH_DEBUG_RENDERER=0 JPH_PROFILE_ENABLED=0
    JPH_DISABLE_TEMP_ALLOCATOR_NAMES=1 JPH_USE_CUSTOM_ALLOCATOR=0)
file(GLOB_RECURSE _jolt_sources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/dependencies/JoltPhysics/Jolt/*.cpp")
add_library(JoltPhysics STATIC ${_jolt_sources})
target_include_directories(JoltPhysics PUBLIC dependencies/JoltPhysics)
target_compile_definitions(JoltPhysics PUBLIC ${JOLT_COMPILE_DEFINITIONS})
target_link_libraries(JoltPhysics PUBLIC Threads::Threads)

include("${PROJECT_SOURCE_DIR}/cmake/Box2DFrictionCompat.cmake")
mikan_box2d_friction_sources("${PROJECT_SOURCE_DIR}" _box2d_sources BOX2D_PRIVATE_SOURCE_DIR)
add_library(Box2D STATIC ${_box2d_sources})
set_target_properties(Box2D PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_include_directories(Box2D PUBLIC dependencies/box2d/include PRIVATE
    "${BOX2D_PRIVATE_SOURCE_DIR}" dependencies/box2d/extern/simde)
if(UNIX)
    target_link_libraries(Box2D PUBLIC m)
endif()

# SDL provides the production file/base-path API. No window/audio backend is
# needed by these targets; do not require X11, Wayland, ALSA or a Vulkan loader.
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_VIDEO ${MIKAN_SOFTWARE_VULKAN} CACHE BOOL "" FORCE)
if(MIKAN_SOFTWARE_VULKAN)
    set(SDL_X11 ON CACHE BOOL "" FORCE)
    set(SDL_WAYLAND OFF CACHE BOOL "" FORCE)
    set(SDL_VULKAN ON CACHE BOOL "" FORCE)
    set(SDL_OPENGL OFF CACHE BOOL "" FORCE)
    set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
endif()
set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_JOYSTICK OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
set(SDL_UNIX_CONSOLE_BUILD ON CACHE BOOL "" FORCE)
add_subdirectory(dependencies/SDL3 EXCLUDE_FROM_ALL)
include("${PROJECT_SOURCE_DIR}/cmake/AssetIO.cmake")
mikan_add_asset_io("${PROJECT_SOURCE_DIR}" SDL3-static)

# Exercise the real PNG fallback and independent WebP decoder without a GPU.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(SDLIMAGE_VENDORED ON CACHE BOOL "" FORCE)
set(SDLIMAGE_BACKEND_STB ON CACHE BOOL "" FORCE)
foreach(format AVIF JXL TIF WEBP)
    set(SDLIMAGE_${format} OFF CACHE BOOL "" FORCE)
endforeach()
set(SDLIMAGE_SAMPLES OFF CACHE BOOL "" FORCE)
set(SDLIMAGE_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(dependencies/SDL3_image EXCLUDE_FROM_ALL)
include("${PROJECT_SOURCE_DIR}/cmake/ImageIO.cmake")
mikan_add_image_io("${PROJECT_SOURCE_DIR}" SDL3-static SDL3_image::SDL3_image-static)

add_library(MikanCpuCore STATIC src/Core/ProjectManager.cpp src/Core/Log.cpp src/Core/JobSystem.cpp src/Core/RuntimeDiagnostics.cpp
    src/Core/Physics2DManager.cpp src/Core/RuntimeCapabilities.cpp)
target_link_libraries(MikanCpuCore PUBLIC MikanCpuHeaders SDL3::SDL3-static Threads::Threads Box2D)
target_link_libraries(MikanCpuCore PUBLIC MikanAssetIO)

add_library(MikanCpuImGui STATIC dependencies/imgui/imgui.cpp
    dependencies/imgui/imgui_draw.cpp dependencies/imgui/imgui_tables.cpp
    dependencies/imgui/imgui_widgets.cpp)
target_link_libraries(MikanCpuImGui PUBLIC MikanCpuHeaders)

add_library(MikanMmdRuntime STATIC src/Animation/VmdMotion.cpp
    src/Animation/MMD/Base/MMDTypes.cpp src/Animation/MMD/Model/MMDIkSolver.cpp
    src/Animation/MMD/Model/MMDModel.cpp src/Animation/MMD/Model/MMDMorph.cpp
    src/Animation/MMD/Model/MMDNode.cpp src/Animation/MMD/Model/PMXFile.cpp
    src/Animation/MMD/Model/VMDAnimation.cpp src/Animation/MMD/Model/VMDFile.cpp
    src/Animation/MMD/Physics/MMDPhysics.cpp src/Animation/MmdRuntime.cpp)
target_link_libraries(MikanMmdRuntime PUBLIC MikanCpuHeaders JoltPhysics)
if(NOT WIN32)
    find_package(Iconv REQUIRED)
    target_link_libraries(MikanMmdRuntime PRIVATE Iconv::Iconv)
endif()

function(mikan_cpu_executable target source)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE MikanCpuHeaders ${ARGN})
endfunction()

function(mikan_cpu_test target source)
    mikan_cpu_executable(${target} ${source} ${ARGN})
    # Existing contracts use assert; keep checks enabled in Release too.
    # MMD's Check-based executable retains the Jolt library's NDEBUG setting
    # because Jolt's inline API must agree with its compiled assertion ABI.
    if(MSVC)
        target_compile_options(${target} PRIVATE /UNDEBUG)
    else()
        target_compile_options(${target} PRIVATE -UNDEBUG)
    endif()
    if(BUILD_TESTING)
        add_test(NAME ${target} COMMAND ${target})
        set_tests_properties(${target} PROPERTIES TIMEOUT 120)
    endif()
endfunction()

mikan_cpu_test(MikanFrameVertexArena2DTests tests/FrameVertexArena2DTests.cpp)
mikan_cpu_test(MikanClipStack2DTests tests/ClipStack2DTests.cpp)
mikan_cpu_test(MikanLightField2DTests tests/LightField2DTests.cpp)
mikan_cpu_test(MikanSpriteClipPlayerTests tests/SpriteClipPlayerTests.cpp)

mikan_cpu_test(MikanAnimationTimelineTests tests/AnimationTimelineTests.cpp)
mikan_cpu_test(MikanPoseCrossFadeTests tests/PoseCrossFadeTests.cpp)
mikan_cpu_test(MikanModelVisualEffectsTests tests/ModelVisualEffectsTests.cpp)
mikan_cpu_test(MikanEcsConstructionBatchTests tests/EcsConstructionBatchTests.cpp)
mikan_cpu_test(MikanEcsRegistrationLifetimeTests tests/EcsRegistrationLifetimeTests.cpp)
target_compile_definitions(MikanEcsRegistrationLifetimeTests PRIVATE MIKAN_ECS_REGISTRATION_TEST_STANDALONE)
mikan_cpu_test(MikanGameplay2DQueryTests tests/Gameplay2DQueryTests.cpp)
mikan_cpu_test(MikanConvexQuery2DTests tests/ConvexQuery2DTests.cpp)
mikan_cpu_test(MikanStaticAabbIndex2DTests tests/StaticAabbIndex2DTests.cpp)
mikan_cpu_test(MikanPrimitiveVisibility2DTests tests/PrimitiveVisibility2DTests.cpp)
mikan_cpu_test(MikanRenderWorld2DListsTests tests/RenderWorld2DListsTests.cpp)
mikan_cpu_test(MikanBitmapFont2DTests tests/BitmapFont2DTests.cpp)
mikan_cpu_test(MikanCurveSamplerTests tests/CurveSamplerTests.cpp)
mikan_cpu_test(MikanCameraFollow2DTests tests/CameraFollow2DTests.cpp)
mikan_cpu_test(MikanCameraShake2DTests tests/CameraShake2DTests.cpp)
mikan_cpu_test(MikanParticleCurves2DTests tests/ParticleCurves2DTests.cpp)
mikan_cpu_test(MikanAudioMusicPlaybackTests tests/AudioMusicPlaybackTests.cpp)
target_sources(MikanAudioMusicPlaybackTests PRIVATE src/Core/AudioManager.cpp src/StbVorbis.c src/Core/Log.cpp)
target_include_directories(MikanAudioMusicPlaybackTests PRIVATE include/Core)
target_link_libraries(MikanAudioMusicPlaybackTests PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
target_link_libraries(MikanAudioMusicPlaybackTests PRIVATE MikanAssetIO)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    mikan_cpu_test(MikanAudioAssetVfsTests tests/AudioAssetVfsTests.cpp SDL3::SDL3-static Threads::Threads ${CMAKE_DL_LIBS})
    target_sources(MikanAudioAssetVfsTests PRIVATE src/Core/AudioManager.cpp src/StbVorbis.c src/Core/Log.cpp)
    target_include_directories(MikanAudioAssetVfsTests PRIVATE include/Core)
    target_compile_definitions(MikanAudioAssetVfsTests PRIVATE MIKAN_AUDIO_SDL_VFS=1)
    target_link_options(MikanAudioAssetVfsTests PRIVATE "-Wl,--wrap=SDL_IOFromFile")
    target_link_libraries(MikanAudioAssetVfsTests PRIVATE MikanAssetIO)
endif()

mikan_cpu_test(MikanInputPointerTests tests/InputPointerTests.cpp MikanCpuCore)
target_sources(MikanInputPointerTests PRIVATE src/Core/InputSystem.cpp)
mikan_cpu_test(MikanBox2DFrictionCompatTests tests/Box2DFrictionCompatTests.cpp Box2D)

mikan_cpu_executable(MikanMmdTests tests/MmdRuntimeTests.cpp MikanMmdRuntime)
if(BUILD_TESTING)
    add_test(NAME mmd_interpolation COMMAND MikanMmdTests --interpolation)
    add_test(NAME mmd_physics COMMAND MikanMmdTests --physics)
    set_tests_properties(mmd_interpolation mmd_physics PROPERTIES TIMEOUT 120)
endif()
mikan_cpu_test(MikanCpuCoreTests tests/CpuCoreTests.cpp MikanCpuCore Box2D)
mikan_cpu_executable(MikanProjectAssetLinksTests tests/ProjectAssetLinksTests.cpp MikanCpuCore)
if(BUILD_TESTING)
    add_test(NAME project_asset_links COMMAND ${CMAKE_COMMAND}
        -DTEST_EXECUTABLE=$<TARGET_FILE:MikanProjectAssetLinksTests>
        -DFIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/test-data/asset-links
        -P ${PROJECT_SOURCE_DIR}/cmake/RunAssetLinksTest.cmake)
    set_tests_properties(project_asset_links PROPERTIES TIMEOUT 120)
endif()
mikan_cpu_test(MikanViewportResolutionTests tests/ViewportResolutionTests.cpp MikanCpuImGui)
mikan_cpu_test(MikanViewportDockLayoutTests tests/ViewportDockLayoutTests.cpp MikanCpuImGui)
mikan_cpu_test(MikanVoxSurfaceReductionTests tests/VoxSurfaceReductionStatsTests.cpp)
add_executable(MikanVoxModelStats tools/standalone/VoxModelStats.cpp src/Rendering/VoxLoader.cpp)
target_include_directories(MikanVoxModelStats PRIVATE include/Rendering include/Core src)
target_link_libraries(MikanVoxModelStats PRIVATE MikanCpuCore)
if(BUILD_TESTING)
    add_test(NAME vox_model_surface_contracts COMMAND MikanVoxModelStats --self-test)
    set_tests_properties(vox_model_surface_contracts PROPERTIES TIMEOUT 120)
endif()
mikan_cpu_test(MikanEmissiveLightIndexTests tests/EmissiveLightIndexTests.cpp)
mikan_cpu_test(MikanRayTracingDeformationTests tests/RayTracingDeformationTests.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    mikan_cpu_test(MikanLinuxVmdEncodingTests tests/LinuxVmdEncodingTests.cpp MikanMmdRuntime)
endif()
find_package(Python3 COMPONENTS Interpreter)
if(BUILD_TESTING AND Python3_Interpreter_FOUND)
    mikan_cpu_executable(MikanImageIOTests tests/ImageIOTests.cpp MikanImageIO)
    add_test(NAME texture_compression COMMAND ${Python3_EXECUTABLE}
        ${PROJECT_SOURCE_DIR}/tests/TextureCompressionTests.py $<TARGET_FILE:MikanImageIOTests>)
    set_tests_properties(texture_compression PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
    mikan_cpu_executable(MikanAssetPackTests tests/AssetPackTests.cpp MikanAssetIO)
    add_test(NAME asset_pack COMMAND ${Python3_EXECUTABLE}
        ${PROJECT_SOURCE_DIR}/tests/AssetPackTests.py $<TARGET_FILE:MikanAssetPackTests>)
    set_tests_properties(asset_pack PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    find_program(MIKAN_FFMPEG ffmpeg)
    find_program(MIKAN_FFPROBE ffprobe)
    if(MIKAN_FFMPEG AND MIKAN_FFPROBE)
        set(audio_test_args --desktop-test $<TARGET_FILE:MikanAudioMusicPlaybackTests>)
        if(TARGET MikanAudioAssetVfsTests)
            list(APPEND audio_test_args --vfs-test $<TARGET_FILE:MikanAudioAssetVfsTests>)
        endif()
        add_test(NAME audio_compression COMMAND ${Python3_EXECUTABLE}
            ${PROJECT_SOURCE_DIR}/tests/AudioCompressionTests.py
            --ffmpeg ${MIKAN_FFMPEG} --ffprobe ${MIKAN_FFPROBE} ${audio_test_args})
        set_tests_properties(audio_compression PROPERTIES TIMEOUT 120)
    endif()
    add_test(NAME vox_public_models COMMAND ${Python3_EXECUTABLE}
        ${PROJECT_SOURCE_DIR}/tests/VoxPublicModelsTests.py $<TARGET_FILE:MikanVoxModelStats>
        ${PROJECT_SOURCE_DIR}/tests/fixtures/vox-mit ${CMAKE_CURRENT_BINARY_DIR}/vox-models-report.json)
    set_tests_properties(vox_public_models PROPERTIES TIMEOUT 120)
    add_test(NAME voxel_dda_cpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/VoxelDDAHierarchyTests.py)
    add_test(NAME restir_math_cpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/test_restir_enhanced_math.py)
endif()
if(MIKAN_SOFTWARE_VULKAN)
    message(STATUS "Mikan CPU modules plus geometry-only SDL/Vulkan validation; no full editor/gameplay host")
    include(${PROJECT_SOURCE_DIR}/cmake/SoftwareVulkan.cmake)
else()
    message(STATUS "Mikan CPU validation build: no editor, full gameplay host, graphics backend or gameplay plugins")
endif()

# Asset-free roguelike planning modules; no graphics, audio or proprietary game data.
mikan_cpu_test(MikanRoguelikeTests tests/RoguelikeTests.cpp)
if(EXISTS "${PROJECT_SOURCE_DIR}/examples/RoguelikeCoreDemo.cpp")
    mikan_cpu_executable(MikanRoguelikeDemo examples/RoguelikeCoreDemo.cpp)
endif()

mikan_cpu_test(MikanModelTlasValidationTests tests/ModelTlasValidationTests.cpp)
target_include_directories(MikanModelTlasValidationTests PRIVATE "${PROJECT_SOURCE_DIR}/src")
