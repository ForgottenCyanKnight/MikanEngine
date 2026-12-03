#version 450

// 为 Adreno GPU 强制使用高精度
precision highp float;
precision highp int;

layout(std140, binding = 7) uniform ModelFrame {
    mat4 projView;
    mat4 prevProjView;
    vec3 cameraPosition;
    vec2 taaJitter;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inNormal;      // 压缩：SNORM int8 → 驱动自动归一化 -1..1
layout(location = 2) in vec2 inTexCoord;    // 压缩：HALF float
layout(location = 3) in vec4 inTangent;     // 压缩：xyz=切线方向(SNORM) + w=±1 手性（Bitangent 不再存储，推导）










layout(location = 0) out vec3 fragPosition;
layout(location = 1) out vec3 fragNormal;
layout(location = 2) out highp vec2 fragTexCoord;
layout(location = 3) out vec3 fragTangent;
layout(location = 4) out vec3 fragBitangent;
layout(location = 5) out vec4 fragAlbedoColor;
layout(location = 6) out vec4 fragMaterialData;
layout(location = 7) out vec4 fragTextureFlags;
layout(location = 8) out vec2 fragMotionVector;
layout(location = 9) out vec4 fragCurrentClip;
layout(location = 10) out vec4 fragPreviousClip;
layout(location=6) in vec2 inLightmapUV;
layout(location=11) out vec4 authoredVertex;
layout(location=12) out vec2 authoredUv;
layout(location=13) flat out uvec2 modelVisualEffects;
layout(push_constant) uniform AuthoredMaterial {vec4 effectConfig;vec4 effectLight;vec4 effectRim;vec4 effectTint;} surface;


layout(location = 5) in uint sourceIndex;
layout(set = 1, binding = 0) uniform usamplerBuffer instanceSource;
void main() {
    int base = int(sourceIndex) * 14;
    mat4 inModel = mat4(uintBitsToFloat(texelFetch(instanceSource, base)), uintBitsToFloat(texelFetch(instanceSource, base+1)), uintBitsToFloat(texelFetch(instanceSource, base+2)), uintBitsToFloat(texelFetch(instanceSource, base+3)));
    mat4 inPrevModel = mat4(uintBitsToFloat(texelFetch(instanceSource, base+4)), uintBitsToFloat(texelFetch(instanceSource, base+5)), uintBitsToFloat(texelFetch(instanceSource, base+6)), uintBitsToFloat(texelFetch(instanceSource, base+7)));
    vec4 inAlbedoColor = uintBitsToFloat(texelFetch(instanceSource, base+8));
    vec4 inMaterialData = uintBitsToFloat(texelFetch(instanceSource, base+9));
    vec4 inTextureFlags = uintBitsToFloat(texelFetch(instanceSource, base+10));
    uvec4 inSkinData=texelFetch(instanceSource,base+11);
    // ===== 骨骼蒙皮（GPU 主路径：顶点着色器读 UBO；CPU 蒙皮 fallback 时顶点已预变换，weight 全 0 直通）=====
    vec3 skinPos = inPosition;
    // 解码压缩法线/切线（SNORM 驱动已归一化到 -1..1，再 normalize 稳）+ 推导 bitangent（不再存储）
    vec3 skinNormal = normalize(inNormal.xyz);
    vec3 skinTangent = normalize(inTangent.xyz);
    vec3 skinBitangent = normalize(cross(skinNormal, skinTangent)) * (inTangent.w >= 0.0 ? 1.0 : -1.0);
    // 当前帧世界位置
    vec4 worldPos = inModel * vec4(skinPos, 1.0);
    gl_Position = pc.projView * worldPos;
    gl_Position.xy += pc.taaJitter * gl_Position.w;
    fragPosition = worldPos.xyz;
    modelVisualEffects=inSkinData.zw;
    
    // 上一帧的裁剪空间位置（使用上一帧的 ProjView 和 PrevModelMatrix——均无 jitter，motion 纯运动量）
    vec4 prevWorldPos = inPrevModel * vec4(skinPos, 1.0);
    vec4 prevClipPos = pc.prevProjView * prevWorldPos;
    fragCurrentClip = pc.projView * worldPos;
    fragPreviousClip = prevClipPos;
    
    // Compute a UV-space motion vector after removing current-frame jitter.
    vec2 thisNdc = gl_Position.xy / gl_Position.w - pc.taaJitter;
    
    // 上一帧 NDC 坐标
    vec2 historyNdc = prevClipPos.xy / prevClipPos.w;
    
    // 运动矢量 = 当前帧 NDC - 上一帧 NDC，转换到 UV 空间 [0, 1]（×0.5——[−1,1]→[−0.5,0.5]，采样端 histUV = uv − motion）
    vec2 motionVector = vec2((thisNdc - historyNdc) * 0.5);

    fragMotionVector = motionVector;

    
    mat3 normalMatrix = transpose(inverse(mat3(inModel)));
    fragNormal = normalize(normalMatrix * skinNormal);
    fragTangent = normalize(normalMatrix * skinTangent);
    fragBitangent = normalize(normalMatrix * skinBitangent);
    
    fragTexCoord = inTexCoord;
    fragAlbedoColor = inAlbedoColor;
    fragMaterialData = inMaterialData;
    fragTextureFlags = inTextureFlags;

    authoredVertex=vec4(0);authoredUv=vec2(0);
    if(surface.effectLight.w<-.5){
        if(surface.effectLight.w< -2.5&&surface.effectLight.w> -4.5){
            float direction=surface.effectLight.w< -3.5?-1:1;
            vec3 up=-normalize(vec3(pc.projView[0][1],pc.projView[1][1],pc.projView[2][1]));
            float depth=fragPosition.y<0?1-abs(fragPosition.y)/500:0;
            float value=clamp(direction*dot(normalize(fragNormal),up),0,1)*depth;
            float sparkle=clamp(sin(fragPosition.x+surface.effectConfig.w*5),0,1)*value*.3;
            authoredVertex=vec4(vec3(sparkle),1);authoredUv=inLightmapUV;
        }else{
        vec3 V=normalize(pc.cameraPosition-fragPosition);
        float rim=1-dot(normalize(fragNormal),V);
        float edge=1-surface.effectRim.w;
        float t=clamp((rim-edge)/max(1-edge,.000001),0,1);
        float strength=t*t*(3-2*t)*surface.effectTint.w;
        vec3 up=-normalize(vec3(pc.projView[0][1],pc.projView[1][1],pc.projView[2][1]));
        float depth=fragPosition.y<0?1-abs(fragPosition.y)/256:0;
        authoredVertex=vec4(vec3(strength),clamp((surface.effectLight.w< -4.5?-1:1)*dot(normalize(fragNormal),up),0,1)*depth);
        // -1 faithfully reproduces the source clip projection; -2 anchors XZ
        // in the world for games that explicitly require stable moving cameras.
        vec2 projection=(abs(surface.effectLight.w+2)<.1||abs(surface.effectLight.w+6)<.1)?fragPosition.xz*2:vec2(fragCurrentClip.x,-fragCurrentClip.y);
        authoredUv=projection*surface.effectConfig.xy+vec2(surface.effectConfig.w/20,surface.effectConfig.w)*surface.effectConfig.z;
        }
    }
}
