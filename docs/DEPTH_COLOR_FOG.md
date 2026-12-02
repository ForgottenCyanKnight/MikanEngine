# HDR depth color fog

`postprocess/depth_color_fog.frag.spv` is a reusable postprocess pass. Bind linear HDR scene color at slot 0 and Vulkan depth (0..1, nearest sampling) at slot 1. Use an `rgba16f` target before tonemapping. It uses the regular postprocess camera buffer, including inverse projection and view matrices.

The pass parameters contain a configuration row `[density, surfaceHeightY, stopCount, 0]`, followed by 1–9 rows `[sRGB_R, sRGB_G, sRGB_B, worldHeightY]` in ascending height order. The camera's world Y selects/interpolates the ramp; color values are converted to linear space before mixing with HDR color. Transmission is `exp(-density * submergedDistance)`. Rays crossing the horizontal surface only fog their submerged segment. Empty depth below the surface uses the selected fog color; empty depth above it preserves the scene background. Density <= 0 bypasses the effect.

For a chain without bloom, terminate with `tonemap.frag.spv.no_bloom.spv`. Its slot 1 is the HDR composite. This variant uses the same tone and gamma functions as the default terminal shader, without adding slot 0 as bloom. Binding the same scene to both slots of the default bloom-enabled shader instead adds 20% extra scene energy.

Height stops, surface level and density belong to the project's postprocess JSON. This engine shader does not embed game assets or a fixed water palette.
