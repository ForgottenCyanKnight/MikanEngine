#version 450
#extension GL_GOOGLE_include_directive : require
#include "voxel_fog_common.glsl"

layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D litScene;
layout(binding = 1) uniform sampler2D sceneDepth;
layout(binding = 2) uniform sampler2D waterTarget;
layout(binding = 3) uniform sampler2D scatteredLight;

vec4 UpsampleFog(float distance) {
    ivec2 size = textureSize(scatteredLight, 0);
    vec2 source = fragTexCoord * vec2(size) - 0.5;
    ivec2 first = ivec2(floor(source));
    vec2 fraction = fract(source);
    vec4 sum = vec4(0.0);
    float distanceTolerance = max(0.85, 0.05 * distance);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            vec4 tap = texelFetch(scatteredLight, clamp(first + ivec2(x, y), ivec2(0), size - 1), 0);
            float guide = max(1.0 - abs(tap.a - distance) / distanceTolerance, 0.0);
            float weight = (x == 0 ? 1.0 - fraction.x : fraction.x) *
                           (y == 0 ? 1.0 - fraction.y : fraction.y) * guide;
            sum += vec4(tap.rgb, 1.0) * weight;
        }
    }
    return sum;
}

void main() {
    vec3 color = texture(litScene, fragTexCoord).rgb;
    outColor = vec4(color, 1.0);
    if (abs(pc.cameraPos.w) > 0.001) return;

    FogRay ray = ReconstructFogRay(fragTexCoord, texture(sceneDepth, fragTexCoord).r,
                                   texture(waterTarget, fragTexCoord).rg);
    vec2 airMass = FogRayAirMass(ray);
    vec3 extinction = FogExtinction(airMass);
    vec3 transmittance = exp(-extinction);

    vec4 scattered = UpsampleFog(ray.distance);
    // An unmatched half-resolution sample may lie beyond a foreground silhouette.
    vec3 scattering = scattered.a > 1e-3 ? scattered.rgb / scattered.a :
        FogAmbientLight() * FogScattering(airMass) *
        mix((1.0 - transmittance) / max(extinction, vec3(1e-6)),
            1.0 - 0.5 * extinction, lessThan(extinction, vec3(1e-3)));
    outColor = vec4(color * transmittance + scattering, 1.0);
}
