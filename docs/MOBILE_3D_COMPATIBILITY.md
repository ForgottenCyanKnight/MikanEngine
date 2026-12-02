# Mobile 3D model pipeline compatibility

The model path previously combined 160 bytes of frame constants and 64 bytes of material constants in a 224-byte push-constant range. It also used 18 vertex attributes through location 18. Vulkan only guarantees 128 bytes of push constants and 16 vertex attributes. A desktop software Vulkan screenshot therefore did not establish that a phone could create the same pipeline.

The shared native model renderer now uses:

- Set 0 binding 7: a dynamic uniform buffer for the 160-byte frame snapshot. Allocation respects `minUniformBufferOffsetAlignment`. Each draw/view gets a distinct slot, retained across the existing frame-in-flight buckets; capacity exhaustion refuses a draw rather than overwriting an earlier submitted snapshot.
- Set 1 binding 0: an SSBO referencing the existing 192-byte `ModelInstanceData` layout. Every per-frame/per-call instance upload owns a stable descriptor. Matrices, previous transforms, materials and skin-palette offsets no longer consume vertex attributes. The direct, double-sided, grouped, wireframe, depth and shadow paths bind this descriptor; GPU indirect draws retain their own set 1 representation.
- Six mesh attributes, at locations 0–5. Bone IDs and weights retain their existing compressed bytes and normalization.
- 64 bytes of material push constants. Shadow pushes remain at most 96 bytes. Camera/previous-camera data is no longer pushed.

Mobile geometry uses the four G-buffer color attachments. The extra Hi-Z occluder attachment is omitted on Android/OpenHarmony, along with the corresponding shader outputs. This preserves the real depth attachment used by lighting and depth fog. Desktop keeps its optional Hi-Z/composite slots. Shader variants ending `.mobile.spv` are selected centrally during pipeline creation. Disabling extra outputs must include shader outputs as well as framebuffer and blend-state attachment counts.

`VulkanPipeline::Create` checks push ranges, vertex attribute counts/locations and MRT counts against physical-device limits before calling the driver. `MIKAN_MODEL_TEST_MINIMUM_LIMITS=1` applies the guaranteed 128-byte/16-attribute limits to model-family pipelines on the diagnostic host. This validates a contract, not a phone driver.

After compiling shaders, run `python3 tests/ModelMobileShaderTests.py engine/shaders/spv` or CTest `model_mobile_shader_contract`. It inspects compiled SPIR-V for uniform offsets, descriptor bindings, push ranges, vertex locations and four-output mobile variants. Native scene screenshots and gameplay checks still matter: descriptor bindings and per-view snapshots cannot be validated from shader declarations alone.

The Shark study pause screen shows the device name, push/attribute/MRT limits and loaded-model count, so a remaining device-specific failure can be distinguished from missing model resources. Android minimum SDK and the negotiated Vulkan API version are separate from these per-device limits. No mobile driver compatibility or frame-rate guarantee follows from software Vulkan validation alone.

## Logical asset paths and the Shark device failure

The later device screenshot reported Adreno 750, 256-byte push constants, 32 vertex attributes, 8 color attachments and `LOADED 0/0`. The prior hardware-limit diagnosis did not explain that device. The importer removed a leading `assets/` even though this project's logical path really was `assets/models/...`; its APK entry is `assets/assets/models/...`. This changed a valid path into a missing `models/...` path. The texture resolver repeated the same error. Existing prototypes with a root `models/` directory did not trigger it.

Assimp now uses the shared SDL/AssetIO filesystem on the diagnostic host and mobile; logical directory names are preserved, separators and dot segments are normalized, and glTF material JSON reads go through the same VFS. The old Android adapter's public entry points also preserve the prefix. `model_asset_io` creates an `assets/models` fixture with an external binary buffer, a conflicting root `models` path and a relative texture reference. It reproduces the old failed import, then verifies the shared reader and the existing root-directory layout.

Android/OpenHarmony now request Vulkan 1.0 by default. Desktop full 3D keeps its 1.2 default and can exercise the same lower API with `MIKAN_VULKAN_API_VERSION=1.0`. Device creation uses the legacy core-feature path at 1.0; higher-API ray tracing probes are skipped. The Shark pause panel reports the effective API, model-group count, loaded count and the first model-loading error.
