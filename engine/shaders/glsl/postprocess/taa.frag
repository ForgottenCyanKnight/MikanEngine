// TAA input: current HDR color, history, motion vectors, and depth.
// Reprojection uses the nearest-depth motion vector in a 3x3 neighborhood;
// neighborhood color clipping and motion-adaptive blending reduce ghosting.
#version 450

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D uCurr;     // 当前帧 HDR（线性）
layout(set = 0, binding = 1) uniform sampler2D uHistory;  // 上帧 TAA 输出（HDR 线性）
layout(set = 0, binding = 2) uniform sampler2D uMotion;   // G-Buffer 附件3 运动向量（Nearest——逐像素偏移）
layout(set = 0, binding = 3) uniform sampler2D uDepth;    // G-Buffer 深度（Nearest——NDC z 直存，近处小）
layout(set = 0, binding = 4) uniform sampler2D uSurfaceMask; // cloud alpha, or water mask in the voxel profile

layout(push_constant) uniform PC {
    vec4 cameraPos;
    vec4 sunDir;
    vec4 lightColor;
    // y/z = 上一帧 jitter - 当前帧 jitter（NDC）；w = 历史帧是否有效
    vec4 frameInfo;
    vec4 moonLightColor;
    vec4 temporalControl; // x: voxel profile, yz: current sample offset in UV
} pc;

void main()
{
    bool voxelProfile = pc.temporalControl.x > 0.5;
    // Voxel history is stored on the stable output grid. Undo the current
    // raster offset when reading color and sample motion from that same point.
    vec2 currentUV = vUV + (voxelProfile ? pc.temporalControl.yz : vec2(0.0));
    vec3 curr = texture(uCurr, currentUV).rgb;
    if (pc.frameInfo.w < 0.5) {
        outColor = vec4(curr, 1.0);
        return;
    }
    vec2 texel = 1.0 / vec2(textureSize(uCurr, 0));

    // Accumulate neighborhood color bounds and select the nearest-depth UV.
    float minDepth = 1e30;
    vec2 bestUv = currentUV;
    vec3 nMin = vec3(1e30);
    vec3 nMax = vec3(-1e30);
    float neighborhoodCloudAmount = 0.0;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            vec2 uv = currentUV + vec2(dx, dy) * texel;
            vec3 c = dx == 0 && dy == 0 ? curr : texture(uCurr, uv).rgb;
            if (!voxelProfile) {
                neighborhoodCloudAmount = max(neighborhoodCloudAmount,
                    1.0 - clamp(texture(uSurfaceMask, uv).a, 0.0, 1.0));
            }
            nMin = min(nMin, c);
            nMax = max(nMax, c);
            float d = texture(uDepth, uv).r;
            if (d < minDepth) { minDepth = d; bestUv = uv; }
        }
    }

    // 重投影：用最近深度像素的运动（遮挡边缘修复——中心 velocity 可能指向不存在的表面）
    vec2 motion = texture(uMotion, bestUv).rg;   // Motion is stored as a UV-space delta.
    vec2 jitterDeltaUV = voxelProfile ? vec2(0.0) : pc.frameInfo.yz * 0.5;
    vec2 histUV = vUV - motion + jitterDeltaUV;

    // 历史 UV 出界 → 无效（用当前帧）
    if (any(lessThan(histUV, vec2(0.0))) || any(greaterThan(histUV, vec2(1.0)))) {
        outColor = vec4(curr, 1.0);
        return;
    }

    vec3 hist = texture(uHistory, histUV).rgb;
    // RGB 逐通道 clamp 到邻域范围（无色度泄漏）
    vec3 clamped = clamp(hist, nMin, nMax);

    // α：静止 0.08（强累积）→ 运动 0.5（信任当前帧）；|motion| 是 UV 差（1.0 = 全屏）
    float alpha = mix(0.08, 0.5, clamp(length(motion) * 8.0, 0.0, 1.0));
    if (voxelProfile) {
        // The water pass animates reflections independently of the underlying
        // blocks. Their motion is unreliable on the water and on clear depth.
        if (texture(uSurfaceMask, currentUV).r > 0.0) alpha = max(alpha, 0.8);
        if (texture(uDepth, currentUV).r >= 1.0) alpha = 1.0;
    } else {
        // Cloud coverage varies independently of the geometry motion vectors.
        alpha = max(alpha, smoothstep(0.02, 0.35, neighborhoodCloudAmount) * 0.45);
        float transmittance = clamp(texture(uSurfaceMask, currentUV).a, 0.0, 1.0);
        if (minDepth >= 0.9999 && transmittance < 0.995) alpha = 1.0;
    }
    outColor = vec4(mix(clamped, curr, alpha), 1.0);
}
