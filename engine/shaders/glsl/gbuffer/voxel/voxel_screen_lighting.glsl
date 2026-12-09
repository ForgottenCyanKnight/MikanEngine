#ifndef MIKAN_VOXEL_SCREEN_LIGHTING_GLSL
#define MIKAN_VOXEL_SCREEN_LIGHTING_GLSL

// The inverse camera projection retains the geometry pass's clip-space jitter.
vec2 VoxelViewToUv(vec3 position, vec2 projectionScale) {
    float perspectiveW = abs(pc.invProj[2].w) > 1e-6 ? -position.z : 1.0;
    vec2 ndc = (position.xy / max(perspectiveW, 1e-5) - pc.invProj[3].xy) * projectionScale;
    return ndc * 0.5 + 0.5;
}

float VoxelViewDepth(float depth) {
    return (pc.invProj[2].z * depth + pc.invProj[3].z) /
           (pc.invProj[2].w * depth + pc.invProj[3].w);
}

bool VoxelDepthAtUv(vec2 uv, ivec2 size, out ivec2 pixel, out float depth) {
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) return false;
    pixel = ivec2(uv * vec2(size));
    depth = texelFetch(sceneDepth, pixel, 0).r;
    return depth < 1.0;
}

vec3 VoxelViewPosition(ivec2 pixel, vec2 invSize, float depth) {
    vec2 ndc = (vec2(pixel) + 0.5) * (2.0 * invSize) - 1.0;
    vec4 position = pc.invProj * vec4(ndc, depth, 1.0);
    return position.xyz / position.w;
}

float VoxelScreenSpaceShadow(vec3 viewPosition, vec3 viewNormal, vec3 viewLightDir) {
    float viewDepth = -viewPosition.z;
    ivec2 size = textureSize(sceneDepth, 0);
    vec2 invSize = 1.0 / vec2(size);
    vec2 projectionScale = 1.0 / vec2(pc.invProj[0].x, pc.invProj[1].y);
    float planeBias = clamp(0.00045 * viewDepth, 0.022, 0.38);
    vec3 origin = viewPosition + viewNormal * planeBias;
    bool perspective = abs(pc.invProj[2].w) > 1e-6;
    float projectionDepth = perspective ? max(-origin.z, 0.01) : 1.0;
    float depthSlope = perspective ? viewLightDir.z / projectionDepth : 0.0;
    // Differentiate the projected ray at its origin; wide FOVs and distant
    // receivers get a longer world-space step for the same pixel spacing.
    vec2 pixelSlope = 0.5 * vec2(size) * projectionScale *
                      (viewLightDir.xy + origin.xy * depthSlope) / projectionDepth;
    float pixelsPerBlock = length(pixelSlope);
    if (pixelsPerBlock < 1e-4) return 0.0;

    vec2 originPixel = VoxelViewToUv(origin, projectionScale) * vec2(size);
    vec2 pixelDirection = pixelSlope / pixelsPerBlock;
    // Scale the stride in view space with perspective depth and field of view.
    // The sample count and the viewport bound the trace at every depth.
    float baseWorldStep = perspective
        ? max(0.045, 0.0035 * viewDepth * abs(pc.invProj[1].y)) : 0.045;
    float baseStepPixels = clamp(baseWorldStep * pixelsPerBlock, 1.1, 12.0);
    float travelPixels = 0.0;
    float best = 0.0;
    ivec2 lastPixel = ivec2(fragTexCoord * vec2(size));
    for (int i = 0; i < 12; ++i) {
        travelPixels += baseStepPixels * (1.0 + 0.30 * float(i));
        // Invert the ray's perspective projection to land on the chosen
        // pixel interval even when the ray advances toward the camera.
        float denominator = pixelsPerBlock + travelPixels * depthSlope;
        if (denominator <= 1e-4) break;
        float distanceAlongRay = travelPixels / denominator;
        float rayDepth = -(origin.z + viewLightDir.z * distanceAlongRay);
        if (rayDepth <= 0.01) break;
        vec2 samplePixel = originPixel + pixelDirection * travelPixels;
        if (any(lessThan(samplePixel, vec2(0.0))) ||
            any(greaterThanEqual(samplePixel, vec2(size)))) break;
        ivec2 pixel = ivec2(samplePixel);
        if (all(equal(pixel, lastPixel))) continue;
        lastPixel = pixel;
        float depth = texelFetch(sceneDepth, pixel, 0).r;
        if (depth >= 1.0) continue;
        float depthBias = max(0.00065 * rayDepth, 0.012);
        float thickness = 0.12 + 0.010 * rayDepth;
        float depthW = pc.invProj[2].w * depth + pc.invProj[3].w;
        float depthZ = pc.invProj[2].z * depth + pc.invProj[3].z;
        // Test the homogeneous gap before dividing by the reconstructed W.
        float gapTimesW = fma(rayDepth, depthW, depthZ);
        if (gapTimesW <= depthBias * depthW || gapTimesW >= thickness * depthW) continue;
        vec3 blockerDelta = VoxelViewPosition(pixel, invSize, depth) - viewPosition;
        if (dot(blockerDelta, viewNormal) <= planeBias || dot(blockerDelta, viewLightDir) <= 0.0) continue;
        float gap = gapTimesW / depthW;
        float coverage = smoothstep(depthBias, depthBias * 2.5, gap) *
                         (1.0 - smoothstep(thickness * 0.55, thickness, gap));
        best = max(best, coverage);
        if (best >= 0.94) break;
    }
    return best;
}

float VoxelSSAO(vec3 viewPosition, vec3 viewNormal) {
    const int sampleCount = 10;
    const float azimuthStep = 1.618033988 * 3.141592654 * 1.0003 * 6.0;
    const vec2 rotation = vec2(cos(azimuthStep), sin(azimuthStep));
    ivec2 ditherPixel = ivec2(gl_FragCoord.xy);
    int bayer = 0;
    for (int bit = 0; bit < 5; ++bit) {
        int digit = (2 * ((ditherPixel.x ^ ditherPixel.y) & 1)) + (ditherPixel.y & 1);
        bayer = 4 * bayer + digit;
        ditherPixel >>= 1;
    }
    float phase = (float(bayer) + 0.5) / 1024.0;
    vec2 azimuth = vec2(cos(azimuthStep * phase), sin(azimuthStep * phase));
    float viewDepth = -viewPosition.z;
    float radius = mix(0.15 * viewDepth, 0.8, 0.5);
    float thickness = mix(0.15 * viewDepth, 1.0, 0.5);
    ivec2 size = textureSize(sceneDepth, 0);
    vec2 invSize = 1.0 / vec2(size);
    vec2 projectionScale = 1.0 / vec2(pc.invProj[0].x, pc.invProj[1].y);
    float planeBias = clamp(0.00045 * viewDepth, 0.012, 0.04);
    // Test the receiver's biased tangent plane directly in clip coordinates.
    vec4 viewPlane = vec4(viewNormal, -dot(viewNormal, viewPosition) - planeBias);
    vec4 clipPlane = transpose(pc.invProj) * viewPlane;
    float occlusion = 0.0;
    for (int i = 0; i < sampleCount; ++i) {
        float latitude = 2.0 * (float(i) + phase) / float(sampleCount) - 1.0;
        float latitudeCosine = sqrt(max(1.0 - latitude * latitude, 0.0));
        vec3 direction = vec3(azimuth.x * latitudeCosine, latitude, azimuth.y * latitudeCosine);
        vec3 hemisphere = direction + viewNormal;
        hemisphere *= inversesqrt(max(dot(hemisphere, hemisphere), 1e-7));
        azimuth = vec2(azimuth.x * rotation.x - azimuth.y * rotation.y,
                       azimuth.x * rotation.y + azimuth.y * rotation.x);
        // Interleave four radial phases inside the full-resolution pass. The
        // reference gets those phases from four filtered half-resolution pixels.
        float radialPhase = fract(5.0 * phase + 0.25 * float(i));
        vec3 probe = viewPosition + hemisphere * (radialPhase * radius);
        if (probe.z >= -0.01) continue;
        ivec2 pixel;
        float depth;
        if (!VoxelDepthAtUv(VoxelViewToUv(probe, projectionScale), size, pixel, depth)) continue;
        vec2 ndc = (vec2(pixel) + 0.5) * (2.0 * invSize) - 1.0;
        if (dot(clipPlane, vec4(ndc, depth, 1.0)) <= 0.0) continue;
        float gap = VoxelViewDepth(depth) - probe.z;
        if (gap <= 0.0 || gap >= thickness) continue;
        float cosineWeight = clamp(dot(hemisphere, viewNormal), 0.0, 1.0);
        occlusion += cosineWeight * clamp(gap / 0.05, 0.0, 1.0);
    }
    return clamp(1.0 - (1.35 / float(sampleCount)) * occlusion, 0.0, 1.0);
}

vec3 VoxelAOMultiBounce(float visibility, vec3 albedo) {
    vec3 a = 2.0404 * albedo - 0.3324;
    vec3 b = -4.7951 * albedo + 0.6417;
    vec3 c = 2.7552 * albedo + 0.6903;
    vec3 bounced = ((a * visibility + b) * visibility + c) * visibility;
    return clamp(bounced, visibility, 1.0);
}

#endif
