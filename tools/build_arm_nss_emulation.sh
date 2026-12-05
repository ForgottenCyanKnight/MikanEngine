#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "$0")/.." && pwd)
work=${1:-"$root/out/arm-nss-emulation"}
mkdir -p "$work/deps"
work=$(cd -- "$work" && pwd)
ndk=${ANDROID_NDK_HOME:-"${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/opt/android-sdk}}/ndk/28.2.13676358"}
toolchain="$ndk/build/cmake/android.toolchain.cmake"
if [[ ! -f "$toolchain" ]]; then
    echo "Set ANDROID_NDK_HOME to Android NDK 28.2.13676358" >&2
    exit 1
fi

checkout() {
    local remote=$1 tag=$2 revision=$3 destination=$4
    if [[ ! -d "$destination/.git" ]]; then
        git -c advice.detachedHead=false clone --depth 1 --branch "$tag" \
            "https://github.com/$remote.git" "$destination"
    fi
    if [[ $(git -C "$destination" rev-parse HEAD) != "$revision" ]]; then
        echo "Unexpected revision in $destination. Expected $revision" >&2
        exit 1
    fi
}

checkout arm/ai-ml-emulation-layer-for-vulkan release/v0.11.0 276c5e3dd25bd7e62fc63ab43a04d84b71f30998 "$work/source"
sdk_tag=vulkan-sdk-1.4.357.0
checkout KhronosGroup/glslang "$sdk_tag" 168d452a4f460d24b588fed08477a81c44ee27a1 "$work/deps/glslang"
checkout KhronosGroup/SPIRV-Cross "$sdk_tag" 6c09849fe88c48eaed08413aa022aaa136a3a057 "$work/deps/SPIRV-Cross"
checkout KhronosGroup/SPIRV-Headers "$sdk_tag" 29981f65241605e08b0ede4cfeb999fe3b723c6a "$work/deps/SPIRV-Headers"
checkout KhronosGroup/SPIRV-Tools "$sdk_tag" 9a49b0883b9b635689a85b5647dbfcb223268151 "$work/deps/SPIRV-Tools"
checkout KhronosGroup/Vulkan-Headers "$sdk_tag" e3b1eec08173d6b825cd3ac88c885a63b621504a "$work/deps/Vulkan-Headers"
checkout nlohmann/json v3.12.0 55f93686c01528224f448c19128836e7df245f72 "$work/deps/json"

jobs=${MIKAN_BUILD_JOBS:-4}
cmake -S "$work/deps/glslang" -B "$work/host-glslang" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE='-O1 -DNDEBUG' \
    -DENABLE_OPT=OFF -DENABLE_HLSL=OFF -DGLSLANG_TESTS=OFF -DENABLE_GLSLANG_BINARIES=ON
cmake --build "$work/host-glslang" --target glslang-standalone --parallel "$jobs"

cmake -S "$work/source" -B "$work/build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-33 \
    -DANDROID_STL=c++_shared -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE='-O2 -DNDEBUG' \
    -DGLSLANG_EXECUTABLE="$work/host-glslang/StandAlone/glslang" -DGLSLANG_PATH="$work/deps/glslang" \
    -DSPIRV_CROSS_PATH="$work/deps/SPIRV-Cross" -DSPIRV_HEADERS_PATH="$work/deps/SPIRV-Headers" \
    -DSPIRV_TOOLS_PATH="$work/deps/SPIRV-Tools" -DVULKAN_HEADERS_PATH="$work/deps/Vulkan-Headers" \
    -DJSON_PATH="$work/deps/json" -DENABLE_OPT=OFF -DENABLE_HLSL=OFF -DENABLE_GLSLANG_BINARIES=OFF \
    -DGLSLANG_TESTS=OFF -DSPIRV_SKIP_EXECUTABLES=ON -DBUILD_TESTING=OFF \
    -DSPIRV_CROSS_CLI=OFF -DSPIRV_CROSS_ENABLE_TESTS=OFF
cmake --build "$work/build" --target VkLayer_Graph VkLayer_Tensor --parallel "$jobs"

package="$work/android"
mkdir -p "$package/arm64-v8a" "$package/notices"
cp "$work/build/graph/libVkLayer_Graph.so" "$work/build/tensor/libVkLayer_Tensor.so" "$package/arm64-v8a/"
strip_tool=$(sed -n 's/^CMAKE_STRIP:FILEPATH=//p' "$work/build/CMakeCache.txt")
"$strip_tool" --strip-unneeded "$package/arm64-v8a/libVkLayer_Graph.so" "$package/arm64-v8a/libVkLayer_Tensor.so"
cp "$work/source/LICENSES/Apache-2.0.txt" "$work/source/ai-ml-sdk-emulation-layer.spdx.json" "$package/notices/"
cp "$work/deps/glslang/LICENSE.txt" "$package/notices/glslang-LICENSE.txt"
cp "$work/deps/SPIRV-Cross/LICENSE" "$package/notices/SPIRV-Cross-LICENSE.txt"
cp "$work/deps/SPIRV-Headers/LICENSE" "$package/notices/SPIRV-Headers-LICENSE.txt"
cp "$work/deps/SPIRV-Tools/LICENSE" "$package/notices/SPIRV-Tools-LICENSE.txt"
cp "$work/deps/Vulkan-Headers/LICENSE.md" "$package/notices/Vulkan-Headers-LICENSE.md"
cp "$work/deps/Vulkan-Headers/LICENSES/MIT.txt" "$package/notices/Vulkan-Headers-MIT.txt"
cp "$work/deps/json/LICENSE.MIT" "$package/notices/json-LICENSE.txt"
printf 'Gradle opt-in: -PmikanNssEmulationDir=%s\n' "$package"
