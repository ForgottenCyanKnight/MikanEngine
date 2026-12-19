#!/usr/bin/env python3
"""Build the HDR FSR 2.2.1 Vulkan shaders with a portable host compiler."""

import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess

PASSES = {
    "DEPTH_CLIP": "depth_clip",
    "RECONSTRUCT_PREVIOUS_DEPTH": "reconstruct_previous_depth",
    "LOCK": "lock",
    "ACCUMULATE": "accumulate",
    "ACCUMULATE_SHARPEN": "accumulate",
    "RCAS": "rcas",
    "COMPUTE_LUMINANCE_PYRAMID": "compute_luminance_pyramid",
    "GENERATE_REACTIVE": "autogen_reactive",
    "TCR_AUTOGENERATE": "tcr_autogen",
}

DEFINES = {
    "FFX_GPU": 1,
    "FFX_GLSL": 1,
    "FFX_HALF": 0,
    "SPD_NO_WAVE_OPERATIONS": 1,
    "FFX_FSR2_OPTION_HDR_COLOR_INPUT": 1,
    "FFX_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS": 1,
    "FFX_FSR2_OPTION_JITTERED_MOTION_VECTORS": 0,
    "FFX_FSR2_OPTION_INVERTED_DEPTH": 0,
    "FFX_FSR2_OPTION_REPROJECT_USE_LANCZOS_TYPE": 0,
    "FFX_FSR2_OPTION_UPSAMPLE_USE_LANCZOS_TYPE": 2,
}


def reflect(data, descriptor_set=1):
    """Read image and constant buffer bindings from SPIR-V."""
    words = struct.unpack(f"<{len(data) // 4}I", data)
    names, bindings, sets, pointers, images, variables = {}, {}, {}, {}, {}, []
    offset = 5
    while offset < len(words):
        count, opcode = divmod(words[offset], 65536)
        args = words[offset + 1:offset + count]
        offset += count
        if opcode == 5:  # OpName
            names[args[0]] = struct.pack(f"<{len(args) - 1}I", *args[1:]).split(b"\0")[0].decode()
        elif opcode == 71:  # OpDecorate
            if args[1] == 33:
                bindings[args[0]] = args[2]
            elif args[1] == 34:
                sets[args[0]] = args[2]
        elif opcode == 32:  # OpTypePointer
            pointers[args[0]] = args[2]
        elif opcode == 25:  # OpTypeImage
            images[args[0]] = args[6]
        elif opcode == 59:  # OpVariable
            variables.append(args[:3])
    kinds = {kind: [] for kind in ("storage", "sampled", "uniform")}
    for pointer, variable, storage_class in variables:
        if sets.get(variable) != descriptor_set or variable not in bindings:
            continue
        if descriptor_set == 0 and bindings[variable] in (1000, 1001):  # SDK immutable samplers
            continue
        if storage_class == 12 and descriptor_set == 0:  # StorageBuffer, FSR 3.1 counters
            kind = "uavBuffer" if names.get(variable, "").startswith("rw_") else "srvBuffer"
            kinds.setdefault(kind, [])
        else:
            kind = "uniform" if storage_class == 2 else {1: "sampled", 2: "storage"}[images[pointers[pointer]]]
        name = names.get(variable)
        if not name:
            raise ValueError(f"Missing reflection name for binding {bindings[variable]}")
        kinds[kind].append((bindings[variable], name))
    return kinds


def strip_debug(data):
    words = struct.unpack(f"<{len(data) // 4}I", data)
    result = list(words[:5])
    offset = 5
    while offset < len(words):
        count, opcode = divmod(words[offset], 65536)
        if opcode not in {2, 3, 4, 5, 6, 7, 8, 317, 330}:
            result.extend(words[offset:offset + count])
        offset += count
    return struct.pack(f"<{len(result)}I", *result)


def build_shader(compiler, shader, output, sharpen):
    glslc = compiler.stem == "glslc"
    flags = ["--target-env=vulkan1.1", "-fshader-stage=compute", "-O", "-g"] if glslc else [
        "-V", "--target-env", "vulkan1.1", "-S", "comp", "-Os"
    ]
    flags += [f"-D{k}={v}" for k, v in DEFINES.items()]
    flags += [f"-DFFX_FSR2_OPTION_APPLY_SHARPENING={int(sharpen)}", f"-I{shader.parent}"]
    subprocess.run([str(compiler), *flags, "-o", str(output), str(shader)], check=True)
    return output.read_bytes()


def portable_backend(source):
    backend = source.read_text()
    # This build only ships scalar FP32 permutations. Ignore optional physical
    # features that the Vulkan logical device may not have enabled.
    backend, subgroup = re.subn(
        r"(static uint32_t getDefaultSubgroupSize\([^\n]+\)\n\{).*?(\n\})",
        r"\1\n    return 32; // Select the generic permutation, independent of hardware wave size.\2",
        backend, count=1, flags=re.S)
    backend, capabilities = re.subn(
        r"(    // check if extensions are enabled\n).*?(\n    return FFX_OK;)",
        r"\1\2", backend, count=1, flags=re.S)
    if (subgroup, capabilities) != (1, 1):
        raise ValueError("Unexpected FidelityFX Vulkan backend version")
    # Unified-memory devices often expose only host-visible device-local heaps.
    # Keep a valid fallback and prefer dedicated VRAM when both types exist.
    start = backend.index("    uint32_t bestCandidate = UINT32_MAX;")
    end = backend.index("\n    return bestCandidate;\n}", start)
    backend = backend[:start] + """    uint32_t bestCandidate = UINT32_MAX;
    for (uint32_t i = 0; i < memProperties.memoryTypeCount; ++i) {
        const auto flags = memProperties.memoryTypes[i].propertyFlags;
        if (!(memRequirements.memoryTypeBits & (1u << i)) ||
            (flags & requestedProperties) != requestedProperties) continue;

        const bool preferred = requestedProperties == VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
            ? !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
            : (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
        if (bestCandidate == UINT32_MAX || preferred) {
            bestCandidate = i;
            outProperties = flags;
        }
        if (preferred) break;
    }
""" + backend[end:]
    backend = re.sub(r"(->(?:src|dst)QueueFamilyIndex = )0;", r"\1VK_QUEUE_FAMILY_IGNORED;", backend)
    return backend


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--api", type=Path, required=True)
    parser.add_argument("--compiler", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    shader_dir = args.output / "shaders"
    shutil.copytree(args.api / "shaders", shader_dir, dirs_exist_ok=True)
    callbacks = shader_dir / "ffx_fsr2_callbacks_glsl.h"
    # The pinned SDK allocates these views as R32F and RGBA16F.
    glsl = callbacks.read_text()
    formats = {
        "FSR2_BIND_UAV_DILATED_DEPTH, r16f)": "FSR2_BIND_UAV_DILATED_DEPTH, r32f)",
        "FSR2_BIND_UAV_PREPARED_INPUT_COLOR, rgba16)": "FSR2_BIND_UAV_PREPARED_INPUT_COLOR, rgba16f)",
    }
    for source, target in formats.items():
        if glsl.count(source) != 1:
            raise ValueError(f"Unexpected FidelityFX storage image declaration: {source}")
        glsl = glsl.replace(source, target)
    callbacks.write_text(glsl)
    result = ['#include "vk/shaders/ffx_fsr2_shaders_vk.h"', "namespace {"]
    for key, shader in PASSES.items():
        spv = args.output / f"{key.lower()}.spv"
        data = build_shader(args.compiler, shader_dir / f"ffx_fsr2_{shader}_pass.glsl",
                            spv, key == "ACCUMULATE_SHARPEN")
        kinds = reflect(data)
        data = strip_debug(data)
        spv.write_bytes(data)
        result.append(f"alignas(4) const uint8_t {key}_code[] = {{")
        for offset in range(0, len(data), 32):
            result.append(",".join(str(value) for value in data[offset:offset + 32]) + ",")
        result.append("};")
        counts, arrays = [], []
        for kind, resources in kinds.items():
            resources.sort()
            counts.append(str(len(resources)))
            if resources:
                names = ",".join(json.dumps(name) for _, name in resources)
                bindings = ",".join(str(binding) for binding, _ in resources)
                result.append(f"const char* {key}_{kind}_names[] = {{{names}}};")
                result.append(f"const uint32_t {key}_{kind}_bindings[] = {{{bindings}}};")
                arrays.extend([f"{key}_{kind}_names", f"{key}_{kind}_bindings"])
            else:
                arrays.extend(["nullptr", "nullptr"])
        members = ", ".join([f"{key}_code", f"sizeof({key}_code)", *counts, *arrays])
        result.append(f"const Fsr2ShaderBlobVK {key}_blob = {{{members}}};")
    result.extend(["}", "Fsr2ShaderBlobVK fsr2GetPermutationBlobByIndexVK(FfxFsr2Pass pass, uint32_t) {",
                   "    switch (pass) {"])
    result.extend(f"    case FFX_FSR2_PASS_{key}: return {key}_blob;" for key in PASSES)
    result.extend(["    default: return {};", "    }", "}"])
    (args.output / "Fsr2Shaders.cpp").write_text("\n".join(result) + "\n")
    (args.output / "Fsr2Vulkan.cpp").write_text(portable_backend(args.api / "vk/ffx_fsr2_vk.cpp"))


if __name__ == "__main__":
    main()
