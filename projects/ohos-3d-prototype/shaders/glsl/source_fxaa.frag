// Source 26b899c FXAA 3.11; samples the cached AgX/sRGB target.
#version 450
precision highp float;
precision highp int;
layout(binding = 0) uniform sampler2D sceneTexture;
layout(push_constant) uniform ProjectPush {
 vec4 cameraPos;vec4 sunDir;vec4 lightColor;vec4 frameInfo;vec4 moonLight;
 vec4 parameters[3];
} pc;
layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 outColor;

vec3 SampleLdr(vec2 uv)
{
    return texture(sceneTexture, clamp(uv, vec2(0.0), vec2(1.0))).rgb;
}

float FxaaLuma(vec3 color)
{
    return dot(color, vec3(0.299, 0.587, 0.114));
}

float fxaaQuality[12] = float[12](
    1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0);

float FxaaLumaAt(vec2 uv)
{
    return FxaaLuma(SampleLdr(uv) * (1.0 / 0.98));
}

vec3 FxaaColorAt(vec2 uv)
{
    return SampleLdr(uv);
}

// FXAA 3.11 quality profile, kept in sync with the GLES implementation.
// Input is the final AgX/sRGB LDR resolve and view is the source texel size.
vec3 FXAA311(vec3 color, vec2 texCoord, vec2 view)
{
    const float edgeThresholdMin = 0.03125;
    const float edgeThresholdMax = 0.125;
    const float subpixelQuality = 0.75;
    const int iterations = 12;

    float lumaCenter = FxaaLumaAt(texCoord);
    float lumaDown = FxaaLumaAt(texCoord + vec2(0.0, -1.0) * view);
    float lumaUp = FxaaLumaAt(texCoord + vec2(0.0, 1.0) * view);
    float lumaLeft = FxaaLumaAt(texCoord + vec2(-1.0, 0.0) * view);
    float lumaRight = FxaaLumaAt(texCoord + vec2(1.0, 0.0) * view);

    float lumaMin = min(lumaCenter,
        min(min(lumaDown, lumaUp), min(lumaLeft, lumaRight)));
    float lumaMax = max(lumaCenter,
        max(max(lumaDown, lumaUp), max(lumaLeft, lumaRight)));
    float lumaRange = lumaMax - lumaMin;

    if (lumaRange > max(edgeThresholdMin, lumaMax * edgeThresholdMax)) {
        float lumaDownLeft = FxaaLumaAt(texCoord + vec2(-1.0, -1.0) * view);
        float lumaUpRight = FxaaLumaAt(texCoord + vec2(1.0, 1.0) * view);
        float lumaUpLeft = FxaaLumaAt(texCoord + vec2(-1.0, 1.0) * view);
        float lumaDownRight = FxaaLumaAt(texCoord + vec2(1.0, -1.0) * view);

        float lumaDownUp = lumaDown + lumaUp;
        float lumaLeftRight = lumaLeft + lumaRight;
        float lumaLeftCorners = lumaDownLeft + lumaUpLeft;
        float lumaDownCorners = lumaDownLeft + lumaDownRight;
        float lumaRightCorners = lumaDownRight + lumaUpRight;
        float lumaUpCorners = lumaUpRight + lumaUpLeft;

        float edgeHorizontal = abs(-2.0 * lumaLeft + lumaLeftCorners) +
            abs(-2.0 * lumaCenter + lumaDownUp) * 2.0 +
            abs(-2.0 * lumaRight + lumaRightCorners);
        float edgeVertical = abs(-2.0 * lumaUp + lumaUpCorners) +
            abs(-2.0 * lumaCenter + lumaLeftRight) * 2.0 +
            abs(-2.0 * lumaDown + lumaDownCorners);

        bool isHorizontal = edgeHorizontal >= edgeVertical;
        float luma1 = isHorizontal ? lumaDown : lumaLeft;
        float luma2 = isHorizontal ? lumaUp : lumaRight;
        float gradient1 = luma1 - lumaCenter;
        float gradient2 = luma2 - lumaCenter;
        bool is1Steepest = abs(gradient1) >= abs(gradient2);
        float gradientScaled = 0.25 * max(abs(gradient1), abs(gradient2));

        float stepLength = isHorizontal ? view.y : view.x;
        float lumaLocalAverage;
        if (is1Steepest) {
            stepLength = -stepLength;
            lumaLocalAverage = 0.5 * (luma1 + lumaCenter);
        } else {
            lumaLocalAverage = 0.5 * (luma2 + lumaCenter);
        }

        vec2 currentUv = texCoord;
        if (isHorizontal) {
            currentUv.y += stepLength * 0.5;
        } else {
            currentUv.x += stepLength * 0.5;
        }

        vec2 offset = isHorizontal ? vec2(view.x, 0.0) : vec2(0.0, view.y);
        vec2 uv1 = currentUv - offset;
        vec2 uv2 = currentUv + offset;
        float lumaEnd1 = FxaaLumaAt(uv1) - lumaLocalAverage;
        float lumaEnd2 = FxaaLumaAt(uv2) - lumaLocalAverage;
        bool reached1 = abs(lumaEnd1) >= gradientScaled;
        bool reached2 = abs(lumaEnd2) >= gradientScaled;
        bool reachedBoth = reached1 && reached2;

        if (!reached1) {
            uv1 -= offset;
        }
        if (!reached2) {
            uv2 += offset;
        }

        if (!reachedBoth) {
            for (int i = 2; i < iterations; ++i) {
                if (!reached1) {
                    lumaEnd1 = FxaaLumaAt(uv1) - lumaLocalAverage;
                }
                if (!reached2) {
                    lumaEnd2 = FxaaLumaAt(uv2) - lumaLocalAverage;
                }

                reached1 = abs(lumaEnd1) >= gradientScaled;
                reached2 = abs(lumaEnd2) >= gradientScaled;
                reachedBoth = reached1 && reached2;
                if (!reached1) {
                    uv1 -= offset * fxaaQuality[i];
                }
                if (!reached2) {
                    uv2 += offset * fxaaQuality[i];
                }
                if (reachedBoth) {
                    break;
                }
            }
        }

        float distance1 = isHorizontal ? texCoord.x - uv1.x : texCoord.y - uv1.y;
        float distance2 = isHorizontal ? uv2.x - texCoord.x : uv2.y - texCoord.y;
        bool isDirection1 = distance1 < distance2;
        float distanceFinal = min(distance1, distance2);
        float edgeThickness = distance1 + distance2;
        float pixelOffset = -distanceFinal / edgeThickness + 0.5;
        bool isLumaCenterSmaller = lumaCenter < lumaLocalAverage;
        bool correctVariation =
            ((isDirection1 ? lumaEnd1 : lumaEnd2) < 0.0) != isLumaCenterSmaller;
        float finalOffset = correctVariation ? pixelOffset : 0.0;

        float lumaAverage = (1.0 / 12.0) *
            (2.0 * (lumaDownUp + lumaLeftRight) + lumaLeftCorners + lumaRightCorners);
        float subPixelOffset1 = clamp(abs(lumaAverage - lumaCenter) / lumaRange, 0.0, 1.0);
        float subPixelOffset2 = (-2.0 * subPixelOffset1 + 3.0) *
            subPixelOffset1 * subPixelOffset1;
        float subPixelOffsetFinal = subPixelOffset2 * subPixelOffset2 * subpixelQuality;
        finalOffset = max(finalOffset, subPixelOffsetFinal);

        vec2 finalUv = texCoord;
        if (isHorizontal) {
            finalUv.y += finalOffset * stepLength;
        } else {
            finalUv.x += finalOffset * stepLength;
        }
        color = FxaaColorAt(finalUv);
    }

    return color;
}

void main()
{
    vec3 color = SampleLdr(vTexCoord);
    if (int(pc.parameters[0].x) != 0) {
        color = FXAA311(color, vTexCoord, 1.0 / vec2(textureSize(sceneTexture, 0)));
    }
    // The source final 0.98 display scale is already stored in tonemap.
    outColor = vec4(clamp(color, vec3(0.0), vec3(1.0)), 1.0);
}
