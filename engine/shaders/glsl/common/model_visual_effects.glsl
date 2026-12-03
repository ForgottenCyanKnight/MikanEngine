#ifndef MIKAN_MODEL_VISUAL_EFFECTS_GLSL
#define MIKAN_MODEL_VISUAL_EFFECTS_GLSL

// World-space value-noise dissolve shared by color, pre-depth and both shadow
// passes. Keep the source threshold identical so the body's light/shadow
// silhouette recedes with the visible surface instead of leaving solid depth.
float MikanDissolveHash(vec3 p)
{
    p = fract(p * 0.3183099 + vec3(0.1, 0.17, 0.13));
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float MikanDissolveNoise(vec3 p)
{
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(MikanDissolveHash(i),
                MikanDissolveHash(i + vec3(1.0, 0.0, 0.0)), f.x),
            mix(MikanDissolveHash(i + vec3(0.0, 1.0, 0.0)),
                MikanDissolveHash(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),
        mix(mix(MikanDissolveHash(i + vec3(0.0, 0.0, 1.0)),
                MikanDissolveHash(i + vec3(1.0, 0.0, 1.0)), f.x),
            mix(MikanDissolveHash(i + vec3(0.0, 1.0, 1.0)),
                MikanDissolveHash(i + vec3(1.0, 1.0, 1.0)), f.x), f.y), f.z);
}

// Fragment-stage helper. amount=0 keeps the material's normal depth/color.
void MikanDissolveDiscard(vec3 worldPosition, float amount)
{
    if (amount > 0.0 &&
        MikanDissolveNoise(worldPosition * 5.0) < amount * 1.18 - 0.09) {
        discard;
    }
}

// Add in linear HDR after lighting. This glow is independent of illumination
// and material emissive factors, including materials whose emission is zero.
vec3 MikanDissolveEmber(vec3 worldPosition, float amount)
{
    if (!(amount > 0.0)) return vec3(0.0);
    float noise = MikanDissolveNoise(worldPosition * 5.0);
    float cut = amount * 1.18 - 0.09;
    float edge = 1.0 - smoothstep(0.0, 0.12, abs(noise - cut));
    return vec3(1.6, 0.55, 0.12) * edge * 2.0;
}

#endif
