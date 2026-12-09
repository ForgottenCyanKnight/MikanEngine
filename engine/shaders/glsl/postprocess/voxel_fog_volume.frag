#version 450
#extension GL_GOOGLE_include_directive : require
#include "voxel_fog_common.glsl"

layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outVolume; // Linear in-scattered RGB, ray distance for upsampling.

layout(binding = 0) uniform sampler2D sceneDepth;
layout(binding = 1) uniform sampler2D waterTarget;
layout(binding = 2) uniform sampler2DArrayShadow sunShadow;
layout(binding = 3) uniform sampler2D atmosphereTransmittance;

float SampleSunVisibility(vec3 worldPosition, float viewDepth, float shadowFar) {
    int cascade = -1;
    for (int i = 0; i < 4; ++i) {
        if (viewDepth <= cam.csmSplitFars[i]) {
            cascade = i;
            break;
        }
    }
    if (cascade < 0) return 1.0;

    vec4 clip = cam.csmMatrices[cascade] * vec4(worldPosition, 1.0);
    if (clip.w <= 1e-6) return 1.0;
    vec3 ndc = clip.xyz / clip.w;
    if (any(greaterThan(abs(ndc.xy), vec2(1.0))) || ndc.z < 0.0 || ndc.z > 1.0)
        return 1.0;

    float shadow = texture(sunShadow, vec4(ndc.xy * 0.5 + 0.5, float(cascade), ndc.z));
    float edge = max(abs(ndc.x), abs(ndc.y));
    float fade = max(smoothstep(0.94, 1.0, edge), smoothstep(shadowFar * 0.85, shadowFar, viewDepth));
    return mix(shadow, 1.0, fade);
}

vec3 FogDirectLight(vec3 direction) {
    float altitude = max(cam.cameraPos.y + 200.0, 0.0);
    float horizon = clamp(direction.y * 12.0, 0.0, 1.0);
    vec3 skyTransmittance = GetTransmittanceToSun(atmosphereTransmittance, BOTTOM_RADIUS + altitude, direction.y);
    vec3 color = SOLAR_IRRADIANCE * skyTransmittance * pc.lightColor.rgb * pc.sunDir.w;
    vec3 lunarAlbedo = pc.sunDir.y < 0.0 ? vec3(0.04, 0.065, 0.10) : vec3(1.0);
    return color * lunarAlbedo * (horizon * FogTwilightGain());
}

void main() {
    outVolume = vec4(0.0);
    if (abs(pc.cameraPos.w) > 0.001) return;

    FogRay ray = ReconstructFogRay(fragTexCoord, texture(sceneDepth, fragTexCoord).r,
                                   texture(waterTarget, fragTexCoord).rg);
    outVolume.a = ray.distance;
    if (ray.distance <= 0.0) return;

    vec2 scale = FogDensityScale();
    float lowestHeight = ray.origin.y + min(ray.direction.y * ray.distance, 0.0);
    if (max(FogExtinction(ray.distance * scale * FogDensityAtHeight(lowestHeight)).b, 0.0) < 1e-4) return;

    vec3 lightDirection = normalize(pc.sunDir.xyz) * (pc.sunDir.y < 0.0 ? -1.0 : 1.0);
    vec3 sun = FogDirectLight(lightDirection);
    vec3 ambient = FogAmbientLight();
    vec2 phase = FogPhase(clamp(dot(ray.direction, lightDirection), -1.0, 1.0));
    float shadowFar = max(max(cam.csmSplitFars.x, cam.csmSplitFars.y),
                          max(cam.csmSplitFars.z, cam.csmSplitFars.w));
    bool traceShadows = cam.csmParams.y > 0.5 && shadowFar > 0.0 && any(greaterThan(sun, vec3(0.0)));

    // Geometrically spaced segments from the HSPE top-quality path.
    // Jitter only the shadow lookup so that extinction stays stable.
    const int stepCount = 22;
    const float stepRatio = 1.1343125; // pow(16, 1 / stepCount)
    float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float stepLength = ray.distance * ((stepRatio - 1.0) / 15.0);
    float start = 0.0;
    vec3 transmittance = vec3(1.0);
    vec3 inscattering = vec3(0.0);
    for (int i = 0; i < stepCount; ++i) {
        float midpoint = start + stepLength * 0.5;
        vec2 airMass = scale * FogDensityAtHeight(ray.origin.y + ray.direction.y * midpoint) * stepLength;
        vec3 extinction = FogExtinction(airMass);
        vec3 segmentTransmittance = exp(-extinction);
        vec3 integratedWeight = mix((1.0 - segmentTransmittance) / max(extinction, vec3(1e-6)),
                                    1.0 - 0.5 * extinction, lessThan(extinction, vec3(1e-3)));

        float shadowPosition = start + stepLength * mix(0.08, 0.92, noise);
        float viewDepth = shadowPosition * ray.viewDepthPerUnit;
        float visibility = traceShadows && viewDepth < shadowFar
            ? SampleSunVisibility(ray.origin + ray.direction * shadowPosition, viewDepth, shadowFar)
            : 1.0;
        vec3 lit = sun * visibility * FogScattering(airMass * phase);
        vec3 unoccluded = ambient * FogScattering(airMass);
        inscattering += transmittance * integratedWeight * (lit + unoccluded);
        transmittance *= segmentTransmittance;
        start += stepLength;
        stepLength *= stepRatio;
    }
    outVolume.rgb = inscattering;
}
