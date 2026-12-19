# AMD FidelityFX Super Resolution 3.1.4

Source is a subset of [FidelityFX SDK v1.1.4](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/c6efa6bf7f2027b3ec94f28578bb5965eabb9e55) under the [MIT license](LICENSE.txt).
The tree contains the upscaler, Optical Flow and Frame Interpolation components, shared host and GPU headers, the Vulkan backend, and the GLSL passes. The engine owns presentation and does not link the SDK swapchain replacement.

## Local Vulkan port

- The private target in `cmake/Fsr31.cmake` isolates SDK headers and renames colliding symbols via `cmake/Fsr31Compat.h`. Never include the two SDKs' headers together.
- `tools/build_fsr31_vk.py` compiles the FP32 HDR variants, including RCAS, using glslangValidator or glslc. Motion is in render resolution, unjittered, with conventional near-to-far depth. SPD uses shared memory. The SDK's immutable samplers use bindings 1000 and 1001. Shader code and reflection are embedded in the native library.
- `ffx_fsr3upscaler.h` has extra opaque context storage for 32-bit wchar_t. The SDK's static size check remains enabled. `ffx_message.cpp` includes the header defining FFX_UNUSED.
- The Vulkan backend uses natural scratch alignment, a unified-memory fallback, the required uniform allocation size, and a descriptor pool sized for the compiled image and buffer bindings. It advertises only the compiled shader features. The frame-generation callback is unset. Partial pipelines are cleaned up on driver rejection.
- The Vulkan luma history declaration uses rgba16f to match both history images created by the 3.1.4 host code. The API's history weights, jitter algorithm and reconstruction math are unchanged.

## Frame generation

- The generator runs the SDK preparation, optical flow and interpolation dispatches on the game queue. It uses standalone contexts so that either FSR 2 or FSR 3.1 can supply the HUD-free HDR image. The engine handles reset frames, synchronization and composition in the VOX sun runtime.
- The GLSL build embeds the FP32 passes with storage buffer reflection. Portable optical flow reductions use shared memory to avoid assuming a specific subgroup size. Typed RGBA16F access avoids formatless loads from the interpolation target. The last inpainting pass restores opaque alpha after consuming the repair weight so that both images take the same display transform.
- The host port accommodates 32-bit wchar_t, checks pipeline creation and handles partial initialization. The game can continue presenting real frames if the optional generator is unavailable.
