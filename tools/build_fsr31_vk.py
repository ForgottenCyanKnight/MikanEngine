#!/usr/bin/env python3
"""Build the FP32 HDR Vulkan permutations of AMD FSR 3.1.4 without Windows tools."""
import argparse
import json
from pathlib import Path
import struct
import subprocess

from build_fsr2_vk import reflect, strip_debug

PASSES = ("prepare_inputs", "luma_pyramid", "shading_change_pyramid",
          "shading_change", "prepare_reactivity", "luma_instability",
          "accumulate", "accumulate_sharpen", "rcas", "debug_view", "generate_reactive")
OPTIONS = dict(HDR_COLOR_INPUT=1, LOW_RESOLUTION_MOTION_VECTORS=1,
               JITTERED_MOTION_VECTORS=0, INVERTED_DEPTH=0,
               UPSAMPLE_USE_LANCZOS_TYPE=2, REPROJECT_USE_LANCZOS_TYPE=0,
               UPSAMPLE_SAMPLERS_USE_DATA_HALF=0, ACCUMULATE_SAMPLERS_USE_DATA_HALF=0,
               REPROJECT_SAMPLERS_USE_DATA_HALF=1, POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0)


# Enum order is explicit so upstream pass renames fail at build time.
EXTRA = {
    "frameinterpolation": {
        "reconstruct_and_dilate":"reconstruct_and_dilate_pass",
        "setup":"setup_pass", "reconstruct_prev_depth":"reconstruct_previous_depth_pass",
        "game_motion_vector_field":"game_motion_vector_field_pass",
        "optical_flow_vector_field":"optical_flow_vector_field_pass",
        "disocclusion_mask":"disocclusion_mask_pass", "interpolation":"pass",
        "inpainting_pyramid":"compute_inpainting_pyramid_pass", "inpainting":"inpainting_pass",
        "game_vector_field_inpainting_pyramid":"compute_game_vector_field_inpainting_pyramid_pass",
        "debug_view":"debug_view_pass",
    },
    "opticalflow": {
        "prepare_luma":"prepare_luma_pass",
        "generate_optical_flow_input_pyramid":"compute_luminance_pyramid_pass",
        "generate_scd_histogram":"generate_scd_histogram_pass",
        "compute_scd_divergence":"compute_scd_divergence_pass",
        "compute_optical_flow_advanced_v5":"compute_optical_flow_advanced_pass_v5",
        "filter_optical_flow_v5":"filter_optical_flow_pass_v5",
        "scale_optical_flow_advanced_v5":"scale_optical_flow_advanced_pass_v5",
    },
}


def compile_shader(args, effect, name):
    glslc = args.compiler.stem == "glslc"
    flags = (["--target-env=vulkan1.1", "-fshader-stage=compute", "-O", "-g"] if glslc else
             ["-V", "--target-env", "vulkan1.1", "-S", "comp", "-Os"])
    flags += ["-DFFX_GPU=1", "-DFFX_GLSL=1", "-DFFX_HALF=0", "-DFFX_SPD_NO_WAVE_OPERATIONS=1"]
    options = dict(OPTIONS, APPLY_SHARPENING=int(name == "accumulate_sharpen"))
    flags += [f"-DFFX_FSR3UPSCALER_OPTION_{key}={value}" for key, value in options.items()]
    gpu = args.sdk / "include/FidelityFX/gpu"
    stem = {"accumulate_sharpen": "accumulate", "generate_reactive": "autogen_reactive"}.get(name, name)
    src = args.sdk / "src/backends/vk/shaders/fsr3upscaler" / f"ffx_fsr3upscaler_{stem}_pass.glsl"
    if effect in EXTRA:
        flags += ["-DFFX_FRAMEINTERPOLATION_OPTION_LOW_RES_MOTION_VECTORS=1",
                  "-DFFX_FRAMEINTERPOLATION_OPTION_INVERTED_DEPTH=0",
                  "-DFFX_FRAMEINTERPOLATION_OPTION_JITTERED_MOTION_VECTORS=0"]
        src = args.sdk / "src/backends/vk/shaders" / effect / f"ffx_{effect}_{EXTRA[effect][name]}.glsl"
    spv = args.output / (effect + "_" + name + ".spv")
    subprocess.run([str(args.compiler), *flags, f"-I{gpu}", f"-I{gpu}/{effect}",
                    "-o", str(spv), str(src)], check=True)
    data = spv.read_bytes()
    bindings = reflect(data, descriptor_set=0)
    # Keep the Vulkan descriptor pool contract in sync with both compilers.
    for kind, limit in (("uniform", 2), ("sampled", 16), ("storage", 16)):
        if len(bindings[kind]) > limit:
            raise ValueError(f"{name} exceeds {kind} descriptor pool budget")
    data = strip_debug(data)
    spv.write_bytes(data)
    return data, bindings


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("sdk", "output", "compiler"):
        parser.add_argument("--"+key, required=True, type=Path)
    args = parser.parse_args()
    args.output.mkdir(exist_ok=True, parents=True)
    result = ['#include <ffx_shader_blobs.h>', '#include <FidelityFX/host/ffx_fsr3upscaler.h>',
              '#include <FidelityFX/host/ffx_opticalflow.h>',
              '#include <FidelityFX/host/ffx_frameinterpolation.h>',
              'FfxErrorCode ffxIsWave64(FfxEffect, uint32_t, bool& wave) { wave=false; return FFX_OK; }',
              'FfxErrorCode ffxGetPermutationBlobByIndex(FfxEffect effect, FfxPass pass, FfxBindStage, uint32_t, FfxShaderBlob* out) {',
              'switch (effect) {']
    for effect, names in dict(fsr3upscaler=PASSES, **EXTRA).items():
        result.append(f'case FFX_EFFECT_{effect.upper()}: switch(pass) {{')
        for name in names:
            data, bindings = compile_shader(args, effect, name)
            result.append(f'case FFX_{effect.upper()}_PASS_{name.upper()}: {{')
            result.append('static const uint32_t code[] = {')
            for i in range(0, len(data), 64):
                result.append(','.join(map(str, struct.unpack('<%dI' % (len(data[i:i+64])//4), data[i:i+64]))) + ',')
            result.append('};')
            counts, arrays = [], []
            for kind in ('uniform', 'sampled', 'storage', 'srvBuffer', 'uavBuffer'):
                resources = sorted(bindings.get(kind, []))
                counts.append(str(len(resources)))
                if not resources:
                    arrays.extend(['nullptr'] * 4)
                    continue
                for suffix, ty, values in [
                        ('Names', 'char*', [json.dumps(v) for _, v in resources]),
                        ('Slots', 'uint32_t', [str(k) for k, _ in resources]),
                        ('Counts', 'uint32_t', ['1']*len(resources)),
                        ('Spaces', 'uint32_t', ['0']*len(resources))]:
                    arrays.append(kind + suffix)
                    result.append(f'static const {ty} {kind}{suffix}[] = {{' + ','.join(values) + '};')
            result.append('const FfxShaderBlob blob{reinterpret_cast<const uint8_t*>(code),sizeof(code),' +
                          ','.join(counts+['0']*2+arrays) + '};')
            result.append('std::memcpy(out,&blob,sizeof(blob));return FFX_OK; }')
        result.append('default: return FFX_ERROR_INVALID_ARGUMENT; }')
    result.append('default: return FFX_ERROR_INVALID_ARGUMENT; } }')
    (args.output / 'Fsr31Shaders.cpp').write_text('\n'.join(result))


if __name__ == "__main__":
    main()
