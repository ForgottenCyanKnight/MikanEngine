# MikanEngine

See the [documentation index](docs/README.md) for platform builds, packaging and game porting guides in Chinese.

<p align="center">
  <img src="android/app/src/main/res/drawable-nodpi/mikan_engine_icon.png" alt="MikanEngine logo" width="180">
</p>

<p align="center">A C++20, Vulkan and SDL3 2D/3D game engine with project management, a runtime, desktop editor, physics, animation, C++ gameplay plugins and automated validation tools.</p>

<p align="right"><a href="README.md">简体中文</a> · English</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square&logo=cplusplus&logoColor=white" alt="C++20">
  <img src="https://img.shields.io/badge/Vulkan-AC162C?style=flat-square&logo=vulkan&logoColor=white" alt="Vulkan">
  <img src="https://img.shields.io/badge/SDL-3-1E90FF?style=flat-square" alt="SDL3">
  <img src="https://img.shields.io/badge/platform-Windows%20%7C%20Linux%20%7C%20Android%20%7C%20HarmonyOS-555555?style=flat-square" alt="Windows, Linux, Android, HarmonyOS">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-2ea44f?style=flat-square" alt="MIT License"></a>
</p>

<p align="center">
  <a href="#supported-platforms">Platforms</a> ·
  <a href="#sample-projects">Samples</a> ·
  <a href="#technology-and-modules">Technology stack</a> ·
  <a href="#architecture">Architecture</a> ·
  <a href="#current-capabilities">Features</a> ·
  <a href="#dependencies-and-build">Build</a> ·
  <a href="#publish">Publish</a> ·
  <a href="#using-your-own-project">Run and test</a> ·
  <a href="#license">License</a>
</p>

## Supported platforms

| Platform | Build outputs and scope | Build guide |
|---|---|---|
| Windows x64 | Desktop editor, standalone games, C++ gameplay plugins and validation tools. Optional hardware ray tracing and NVIDIA reconstruction. | [Windows build](#windows-x64) |
| Linux x86-64 | SDL3/Vulkan desktop editor, standalone games, gameplay shared libraries, CPU validation and offscreen rendering checks. | [Linux build guide](docs/LINUX.md) |
| Android arm64-v8a | Touch game runtime and signed APKs. The base profile requires Android 7.0 (API 24) and Vulkan 1.0.3. NSS-enabled APKs require Android 13 (API 33) and Vulkan 1.3. | [Android build guide](docs/ANDROID.md) |
| HarmonyOS | The voxel sandbox HAP in `openharmony/` uses the HarmonyOS 6.0 SDK (API 20), with arm64-v8a device and x86_64 emulator builds. | [HAP build guide](openharmony/README.md) |

Full 3D scenes and optional rendering features also depend on the GPU, driver and build configuration.

## Sample projects

| Project | Runtime and content |
|---|---|
| [OHOS gameplay prototype](projects/ohos-physics-parkour/README.md) | Windows editor sample with the hub, forest, parkour, physics parkour, arena, workshop and terrain demo, plus editable title and save-menu previews. |
| [OHOS liquid-glass scene prototype](projects/ohos-3d-prototype/README.md) | Seven editable scenes, a liquid-glass menu and HUD, C++ gameplay, and an Android build. |
| [Voxel sandbox prototype](projects/voxel-sandbox/README.md) | Editable voxel valley with graphics settings, chunk view distance, performance metrics, FSR 2, and Arm NSS. |
| [Pixel Hop Twins](templates/pixel-hop-twins/README.md) | Copyable 2D sample with C++ gameplay, levels and touch UI. |

Project content is separate from the engine. Open a sample in the project manager or select its directory with `--project` or `-ProjectPath`.

## Technology and modules

| Area | Current implementation |
|---|---|
| Language and build | C++20, CMake, Ninja, MSVC, GCC/Clang, and separately compiled desktop gameplay modules |
| Graphics and windowing | Vulkan, SDL3, GLSL/SPIR-V |
| Editor and UI | Dear ImGui, ImGuizmo; runtime Canvas, sprites, text and buttons |
| Scenes and assets | ECS, JSON scenes and Prefabs, Assimp/glTF, VOX, project asset manifests |
| Physics and animation | Jolt 3D, Box2D 2D, skeletal animation, PMX/VMD and MMD physics integration |
| Audio and fonts | miniaudio, stb_vorbis, msdfgen |
| Reconstruction | Raster FSR 2, Arm NSS, NRD REBLUR, and optional NVIDIA DLSS SR/RR and Streamline Frame Generation |

## Architecture

The diagram shows the Windows desktop host and modules. Linux uses `MikanEngine`, `libGame.so`, `libEditor.so` and project gameplay shared libraries. Android builds the selected project's C++ gameplay into `libmikanengine.so`. The HarmonyOS voxel sample launches `libmain.so` through ArkTS and SDL3.

```text
MikanEngine.exe            SDL/Vulkan desktop host, main loop and project startup
├── Game.dll               Shared runtime: rendering, ECS, scenes, physics, animation, audio
├── Editor.dll             Optional desktop editor
└── Game<name>.dll          Project gameplay plugin: public interfaces and independent hot reload

MikanTestRunner.exe        CPU-only gameplay test host
└── Game.dll / GameplayRuntime
```

The editor and gameplay plugins reuse the runtime in `Game.dll`. `MikanTestRunner.exe` executes scene, script, animation and physics logic without creating a window or initializing SDL Video/Vulkan. Rendering validation uses the full host's headless path.

## Current capabilities

### Rendering and reconstruction

- Vulkan model/PBR rendering, sky and atmosphere, shadows, terrain, voxel/VOX geometry, particles, water and 2D rendering.
- glTF skeletal animation, GPU skinning with a CPU fallback, skinned motion vectors, and PMX/VMD playback.
- Raster FSR 2 in the OHOS 3D prototype and voxel sandbox. The sandbox offers 100%, 75%, 50%, and 33% render scales with Arm NSS. Android builds can include Arm ML emulation layers, with FP16 or FP32 selected according to device capabilities. [NSS device requirements](docs/ANDROID.md#体素沙盒-nss)
- Voxel terrain uses 8-byte face instances with half-cell precision. The sandbox offers 12-, 18- and 32-chunk view distances, independent FSR 2 sharpening and CPU/GPU diagnostics. [Voxel face format](include/World/Chunk.h)
- Desktop hardware ray tracing for supported model and VOX geometry, including direct lighting, indirect lighting and reflections. NEE/MIS is the default estimator, with an optional ReSTIR Enhanced path.
- NRD REBLUR diffuse/specular denoising, plus optional DLSS Super Resolution, Ray Reconstruction and Streamline Frame Generation on NVIDIA devices. These paths require suitable GPU, driver and SDK support.
- Configurable TAA, GTAO, SSGI, Bloom, SMAA, CMAA2 and tonemapping; Hi-Z, spatial culling and indirect-draw paths.
- Shader hot reload, raw/reconstructed signal capture, GPU timestamps and RenderDoc/Nsight integration tools.

Scene data passes through RenderWorld snapshots, per-view preparation and culling, geometry/lighting and post-processing. Scene View and Game View maintain separate cameras and view histories. Configuration and device capabilities determine the active post-processing and ray-tracing paths.

### Runtime, editor and tools

- ECS, transform hierarchies, JSON scene saving/loading, Prefabs, project asset-path resolution and asset hot reload.
- Jolt 3D rigid bodies/collision, Box2D 2D physics, character/camera control, audio, 2D Canvas/UI and tilemaps.
- C++ script components, project gameplay DLL compilation and hot reload, plus MMD animation and Jolt physics playback.
- Desktop Scene/Game Views, hierarchy and properties, transform gizmos, asset browsing/previews, material and tilemap editing, a console, logs and rendering debug views.
- Offline scene-schema validation, fixed-step CPU gameplay tests, Vulkan rendering tests and JSON state export.
- Android supports a standalone 2D profile, bitmap fonts, per-project audio and texture cooking, encrypted asset packs and startup integrity verification. [Asset packs](docs/ASSET_PACKS.md) · [APK signing and integrity](docs/ANDROID_INTEGRITY.md)
- MCP, structured scene commands, GameSpec/TestSpec and external-agent workflow interfaces in `tools/`. Model clients submit specifications through these interfaces; execution records logs and evidence.

## Basic project structure

Projects can live outside the engine repository. A regular new project creates `project.json`, `scenes/main.json` and `games/`; add asset directories as needed:

```text
MyProject/
├── project.json
├── scenes/
│   └── main.json
├── games/                 Optional C++ gameplay modules, usually one directory per plugin
├── models/                Project assets added as needed
├── textures/
└── audio/
```

A minimal project manifest:

```json
{
  "formatVersion": 1,
  "name": "MyProject",
  "scene": "scenes/main.json",
  "game": "",
  "resourceRoot": ".",
  "codeRoot": "games",
  "editorPostProcessChain": "",
  "assets": ["scenes/main.json"]
}
```

`scene` selects the default scene. An empty `game` selects no gameplay plugin; otherwise it names the module. `resourceRoot` defines the base for scene asset references, `codeRoot` selects the gameplay source directory, and `assets` lists project resources. `engine/...` references built-in engine assets separately from project resources. An empty scene can use `{"entities": []}`; supported components and fields are defined in the [scene schema](tools/scene_schema.json).

## Project-manager templates

| Template entry | Created content | Resource requirements |
|---|---|---|
| Blank 3D scene | Main camera, directional light, default skybox and manifest | Generated by the engine using built-in defaults |
| Blank 2D scene | Camera2D, Canvas and manifest | Generated by the engine |
| Third-person animation | Copies character, animation, camera, physics, scenes and gameplay source | Requires the corresponding template resources installed locally |
| Snake 2D | Starter gameplay with scene UI, directional controls, growth, food and game-over logic | Requires the corresponding template resources and gameplay source installed locally |
| Pixel Hop Twins 2D | Native C++ platformer with Prisma transformation, two levels, touch controls, pixel drawing and audio | Included in `templates/pixel-hop-twins/`, with separate assets and licenses |

The third-person and Snake entries depend on local project resources that are not distributed in this repository; creation reports missing template resources when they are unavailable. Blank 2D/3D templates generate their scenes directly. Pixel Hop Twins copies a complete standalone project, with resources in `assets/` and notices in `licenses/`; both are included by its build manifest. See the [sample README](templates/pixel-hop-twins/README.md) and [ProjectManagerWindow.cpp](src/Editor/ProjectManagerWindow.cpp).

## Dependencies and build

### Windows x64

Windows builds require the Visual Studio 2022 C++ workload, Windows SDK, CMake **3.30+**, Ninja, Vulkan SDK, PowerShell, Git and Git LFS. LFS manages retained binary dependencies; submodules pin upstream dependencies.

From the repository root:

```powershell
git lfs install
git lfs pull
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\initialize_submodules.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\build.ps1 -ConfigureIfMissing
```

Clone with `--filter=blob:none --no-recurse-submodules` to defer fetching historical file contents, then run the initializer to fetch SDL3, SDL3_image, FSR2, meshoptimizer, and zlib at their pinned commits. The sparse checkouts retain build sources, tools, platform files, and licenses. FSR2 is used by Windows Vulkan builds. Pass `-SDL3Only` or `-SDLImageOnly` to apply the respective rules separately. The default initializer skips the nested SDL3_image codec dependencies and FSR2 sample dependencies.

DLSS Super Resolution (SR) and Ray Reconstruction (RR) use the Windows x64 SDK files pinned to v310.9.1. The initializer downloads each file in the manifest and verifies its SHA-256 hash. Pass `-DLSSOnly` to install that payload on its own. Frame Generation (FG) uses the Windows x64 Streamline binaries in the repository. The default build produces `MikanEngine.exe`, `Game.dll`, `Editor.dll` and shaders. Select individual targets with `-Target Game|Editor|MikanTestRunner|CompileShaders`. Output is written to `out/build/x64-Release/`.

When upgrading from a version with a DLSS submodule, run `git submodule deinit -- dependencies/DLSS` before updating to remove its clean worktree. Run the initializer after updating.

Windows Jolt, Box2D, msdfgen, ImGui and NRD are managed in a separate PC dependency build directory and reused by the runtime/editor. Visual Studio Developer PowerShell can also run `cmake --preset x64-release` followed by `cmake --build --preset x64-release --target MikanEngine`.

### Linux x86-64

Use the `linux-runtime` preset for the editor and runtime. To build a project's C++ gameplay module, configure with `-DMIKAN_PROJECT_PATH=/path/to/project`. [Dependencies, builds and packaging](docs/LINUX.md)

```sh
git submodule update --init --depth 1 -- dependencies/FidelityFX-FSR2
cmake --preset linux-voxel
cmake --build --preset linux-voxel
out/build/linux-voxel/MikanEngine --project "$PWD/projects/voxel-sandbox" --no-editor
```

Use the `linux-cpu` preset for CPU validation. The `linux-voxel` build includes FSR 2. The voxel sandbox guide covers the desktop Arm NSS SDK and emulation layers. [Voxel sandbox build guide](projects/voxel-sandbox/README.md#桌面运行)

### Android arm64

The [Android build guide](docs/ANDROID.md) covers the toolchain, Linux-host commands, and asset and license packaging (Chinese).

`android/` provides the SDL3/Vulkan runtime, touch input and APK build path. It requires Android SDK 36, NDK r28c (28.2.13676358), CMake 3.22.1 and JDK 17 or newer. Both SDL3's Java bridge and native library build from `dependencies/SDL3`. Prepare the submodules, engine shaders and the project's signing configuration before building. [Signing configuration](docs/ANDROID_INTEGRITY.md#构建配置)

```powershell
git submodule update --init --depth 1 -- `
  dependencies/JoltPhysics dependencies/glm dependencies/box2d `
  dependencies/FastNoiseLite dependencies/SDL3 dependencies/SDL3_image `
  dependencies/vulkan dependencies/meshoptimizer dependencies/zlib
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\compile_shaders.ps1
$ProjectPath = "D:\MikanProjects\MyProject"
$SigningConfig = "D:\private\game.signing.json"
.\android\gradlew.bat -p android :app:assembleDebug "-PmikanProjectPath=$ProjectPath" "-PmikanSigningConfig=$SigningConfig" --console=plain
```

Gradle compiles the selected project's gameplay into the Android runtime. It packages the `scene` and `assets` from `project.json` and follows references to assets such as scene textures, TMX tilesets and their images. List additional files loaded by gameplay code in `assets`.

Set `"runtimeProfile": "2d"` at the top level of `project.json` to use the standalone 2D renderer and its smaller engine asset set. Add `"physics2d"` or `"audio"` to the optional `runtimeFeatures` array if the project uses Box2D or audio. The legacy `"android": { "assetProfile": "2d" }` setting continues to select the smaller asset set for the original Android renderer.

Use `.\android\sync_assets.ps1 -ProjectPath $ProjectPath` if you also need the legacy `android/app/src/main/assets/` output. Add `-Offline` when Gradle and its dependencies are already available locally.

Use `-PmikanVoxelPrototype=true` to select the sandbox's Android scene and smaller asset set. Prepare the FSR 2 submodule and pinned Arm NSS SDK before building. [Voxel sandbox Android build](docs/ANDROID.md#体素沙盒-nss)

### HarmonyOS

With the HarmonyOS 6.0 SDK (API 20), run `./openharmony/build_voxel_prototype.ps1` to build the arm64 HAP, or add `-Emulator` for an x86_64 test package. Device installation requires an appropriate signature and device authorization. [Project instructions](openharmony/README.md)

## Using your own project

Start `MikanEngine.exe` to create a project or import `project.json` in the project manager. Select the project explicitly when running, compiling gameplay or packaging:

```powershell
$ProjectPath = "D:\MikanProjects\MyProject"   # Replace with your project directory
.\out\build\x64-Release\MikanEngine.exe --project $ProjectPath
.\out\build\x64-Release\MikanEngine.exe --project $ProjectPath --no-editor

# Build the project plugin when it contains C++ gameplay
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\compile_games.ps1 -ProjectPath $ProjectPath

# Validate the scene; build MikanTestRunner before CPU gameplay testing
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\validate_scene.ps1 "$ProjectPath\scenes\main.json" -ProjectPath $ProjectPath -CheckAssets
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\build.ps1 -Target MikanTestRunner
.\out\build\x64-Release\MikanTestRunner.exe --project $ProjectPath --frames 60 --fixed-dt 0.016666667
.\out\build\x64-Release\MikanEngine.exe --project $ProjectPath --headless --frames 60

```

### Publish

```powershell
# Package into a separate directory; compile any gameplay plugin first
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\publish.ps1 -ProjectPath $ProjectPath -OutDir "D:\MikanBuilds\MyProject"
```

For a blank project without a gameplay module, add `-SkipGames` to the packaging command.

Packaging includes the host, runtime DLLs, selected gameplay plugin, engine/project assets and licenses; it excludes the editor and gameplay source. `tools/test.ps1` runs the `validate`, `gameplay`, `render` and `all` layers with a custom test manifest. Its default manifest references local projects, so supply an available project or your own manifest before using it.

## Repository layout

| Path | Responsibility |
|---|---|
| `src/`, `include/` | Engine implementations and public interfaces organized into Core, Rendering, ECS, Editor, UI, World and other modules |
| `engine/` | Engine shaders, fonts, textures, UI and language resources |
| `cmake/`, `CMakeLists.txt` | Build targets, PC dependencies and optional SDK integration |
| `dependencies/`, `.gitmodules` | Retained third-party files, pinned upstream submodules and provenance manifests |
| `tools/` | Dependency initialization, building, gameplay compilation, validation, packaging and diagnostics |
| `tests/` | Engine-level test sources |
| `android/` | Android project and asset synchronization |
| `openharmony/` | HarmonyOS ArkTS host and voxel sandbox HAP build |
| `projects/` | Included 3D, voxel and OHOS port samples |
| `docs/` | Build, packaging and porting guides, plus focused validation records |
| `templates/` | Copyable built-in samples with separate assets and licenses |
| `lib/` | Prebuilt link/runtime libraries required by the current build |

Local projects other than the explicitly included samples and generated build output are excluded from the source distribution. See the [OHOS sample build guide](docs/OHOS_3D_PROTOTYPE.md) for Android instructions and its manual CI workflow; APKs are published in [GitHub Releases](https://github.com/ForgottenCyanKnight/MikanEngine/releases). See the [documentation index](docs/README.md) for usage guides. Windows tools include the [build script](tools/build.ps1), [dependency initializer](tools/initialize_submodules.ps1), [test script](tools/test.ps1) and [packaging script](tools/publish.ps1).

## License

The engine's own code is licensed under the [MIT License](LICENSE). Third-party libraries, SDKs, derived code and project assets retain their own terms. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), including the Falcor BSD-3-Clause attribution for Enhanced ReSTIR.
