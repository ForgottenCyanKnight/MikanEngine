#ifndef MIKAN_VOXEL_FOG_COMMON_GLSL
#define MIKAN_VOXEL_FOG_COMMON_GLSL

#include "../atmosphere/atmo_common.glsl"

layout(push_constant) uniform FogPushConstants {
    vec4 cameraPos;
    vec4 sunDir;
    vec4 lightColor;
    vec4 frameInfo; // yz = NDC raster jitter
} pc;

layout(binding = 8, std140) uniform FogCamera {
    vec4 cameraPos;
    mat4 proj;
    mat4 view;
    mat4 prevViewProj;
    mat4 invProj;
    mat4 invView;
    mat4 csmMatrices[4];
    vec4 csmSplitFars;
    vec4 csmParams;
} cam;

const float FOG_MAX_DISTANCE = 416.0;
const float FOG_BASE_HEIGHT = 104.0;

// HSPE AtmosphericFog1 compresses the two atmospheric scale heights into world blocks.
// The voxel valley's water column tops out at Y=104.
const vec2 FOG_HALF_HEIGHT = vec2(8000.0, 1200.0) / 256.0;
const vec3 FOG_RAYLEIGH = vec3(0.008239, 0.011803, 0.02717);
const float FOG_MIE_SCATTERING = 0.033;
const float FOG_MIE_EXTINCTION = 0.0363;

struct FogRay {
    vec3 origin;
    vec3 direction;
    float distance;
    float viewDepthPerUnit;
};

vec3 FogViewPosition(vec2 ndc, float depth) {
    vec4 projected = cam.invProj * vec4(ndc, depth, 1.0);
    return projected.xyz / max(projected.w, 1e-6);
}

FogRay ReconstructFogRay(vec2 uv, float depth, vec2 water) {
    vec2 ndc = uv * 2.0 - 1.0 - pc.frameInfo.yz;
    bool hasOpaqueSurface = depth < 0.999999;
    vec3 endpoint = FogViewPosition(ndc, hasOpaqueSurface ? depth : 0.5);
    bool orthographic = abs(cam.proj[3][3]) > 0.5;
    vec3 viewOrigin = orthographic ? vec3(endpoint.xy, 0.0) : vec3(0.0);
    vec3 viewDelta = endpoint - viewOrigin;
    float opaqueDistance = length(viewDelta);
    vec3 viewDirection = viewDelta / max(opaqueDistance, 1e-6);

    // The water pass has already handled the medium below this surface.
    float waterDistance = orthographic
        ? sqrt(max(water.y * water.y - dot(viewOrigin.xy, viewOrigin.xy), 0.0))
        : water.y;
    bool hasWaterSurface = water.x > 0.5 && waterDistance > 0.0 &&
        (!hasOpaqueSurface || waterDistance < opaqueDistance + 0.25);
    float distance = hasWaterSurface ? waterDistance : hasOpaqueSurface ? opaqueDistance : FOG_MAX_DISTANCE;

    FogRay ray;
    ray.origin = cam.cameraPos.xyz + mat3(cam.invView) * viewOrigin;
    ray.direction = mat3(cam.invView) * viewDirection;
    ray.distance = min(distance, FOG_MAX_DISTANCE);
    ray.viewDepthPerUnit = max(-viewDirection.z, 1e-4);
    return ray;
}

vec2 FogDensityScale() {
    const float fogStrength = 2.0;
    float daylightDensity = mix(1.28, 2.56, smoothstep(0.0, 0.2, abs(pc.sunDir.y)));
    return vec2(0.4, 1.4) * daylightDensity * (0.01 * fogStrength * fogStrength);
}

vec2 FogDensityAtHeight(float height) {
    return exp2(-max(height - FOG_BASE_HEIGHT, 0.0) / FOG_HALF_HEIGHT);
}

vec3 FogExtinction(vec2 airMass) {
    return FOG_RAYLEIGH * airMass.x + FOG_MIE_EXTINCTION * airMass.y;
}

vec3 FogScattering(vec2 airMass) {
    return FOG_RAYLEIGH * airMass.x + FOG_MIE_SCATTERING * airMass.y;
}

vec2 FogRayAirMass(FogRay ray) {
    float start = ray.origin.y - FOG_BASE_HEIGHT;
    float end = start + ray.distance * ray.direction.y;
    float low = min(start, end);
    float high = max(start, end);
    float span = high - low;
    vec2 scale = FogDensityScale();
    if (span < 1e-3)
        return ray.distance * scale * FogDensityAtHeight(ray.origin.y);

    // Density is constant below sea level and exponential above it.
    vec2 decay = 0.69314718 / FOG_HALF_HEIGHT;
    float layerStart = max(low, 0.0);
    float layerSpan = max(high, 0.0) - layerStart;
    vec2 delta = decay * layerSpan;
    vec2 integral = mix((1.0 - exp(-delta)) / decay,
                        layerSpan * (1.0 - 0.5 * delta), lessThan(delta, vec2(1e-3)));
    integral *= exp(-decay * layerStart);
    integral += min(high, 0.0) - min(low, 0.0);
    return ray.distance * scale * integral / span;
}

float FogTwilightGain() {
    float altitude = pc.sunDir.y;
    return 1.0 + 12.0 / (1.0 + exp(altitude * (altitude > 0.0 ? 48.0 : 16.0)));
}

vec3 FogAmbientLight() {
    float day = smoothstep(-0.1, 1.0, tanh(3.0 * pc.sunDir.y));
    vec3 sky = vec3(100.0, 114.0, 158.0) / (2.5 * 255.0);
    return day * sky * (0.25 * FogTwilightGain()) * SOLAR_IRRADIANCE * pc.sunDir.w;
}

vec2 FogPhase(float cosine) {
    vec3 g = vec3(-0.2, 0.35, 0.76);
    vec3 gSquared = g * g;
    vec3 denominator = 1.0 + gSquared - 2.0 * cosine * g;
    vec3 mie = (3.0 / (8.0 * PI)) * (1.0 - gSquared) * (1.0 + cosine * cosine) *
               inversesqrt(denominator) / ((2.0 + gSquared) * denominator);
    float rayleigh = (0.8 / (4.0 * PI)) * (1.4 + 0.5 * cosine);
    return vec2(rayleigh, dot(mie, vec3(0.1, 0.8, 0.1)));
}

#endif
