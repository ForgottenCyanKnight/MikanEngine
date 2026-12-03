#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/triangle_debug_begin.glsl"
#include "../common/model_visual_effects.glsl"

// 为 Adreno GPU 强制使用高精度
precision highp float;
precision highp int;

layout(location = 0) in vec3 fragPosition;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in highp vec2 fragTexCoord;
layout(location = 3) in vec3 fragTangent;
layout(location = 4) in vec3 fragBitangent;
    // Material data starts at the offset used by ModelRenderer's push-constant layout.
    layout(push_constant) uniform PC_Material {
    layout(offset = 0) vec4 subMeshMaterial;   // x=metallic y=roughness z=ao (-2-strength selects AO texture) w=mrValid
    layout(offset = 16) vec4 subMeshAlpha;
    layout(offset = 32) vec4 subMeshBaseColorFactor;
    layout(offset = 48) vec4 subMeshEmissiveFactor;
};
layout(location = 5) in vec4 fragAlbedoColor;
layout(location = 6) in vec4 fragMaterialData;
layout(location = 7) in vec4 fragTextureFlags;
layout(location = 8) in vec2 fragMotionVector;
layout(location = 9) in vec4 fragCurrentClip;
layout(location = 10) in vec4 fragPreviousClip;
layout(location=11) in vec4 authoredVertex;
layout(location=12) in vec2 authoredUv;
layout(location=13) flat in uvec2 modelVisualEffects;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outMaterial;
layout(location = 3) out vec4 outMotionVector; // RG16F motion or opted-in RGBA16F linear RGB emission.
#ifdef MIKAN_MOBILE_MRT
vec4 outHiZOccluderDepth;
#else
layout(location = 4) out vec4 outHiZOccluderDepth;
#endif
#ifdef MIKAN_MOBILE_MRT
vec4 outRayMaterial;
#else
layout(location = 5) out vec4 outRayMaterial; // Hybrid-only: independent Le + exact transport tag.
#endif

layout(binding = 0) uniform sampler2D albedoTexture;
layout(binding = 1) uniform sampler2D normalTexture;
layout(binding = 2) uniform sampler2D roughnessTexture;
layout(binding = 3) uniform sampler2D metallicTexture;
layout(binding = 5) uniform sampler2D emissiveTexture;
layout(binding = 8) uniform sampler2D aoTexture;

// 折叠时必须使用 sign-not-zero：GLSL sign(0)=0 会让 -Z 极点与 +Z 极点
// 都编码成 (0,0)，使合成阶段无法恢复法线朝向。
vec2 SignNotZero(vec2 v) {
    return vec2(v.x < 0.0 ? -1.0 : 1.0,
                v.y < 0.0 ? -1.0 : 1.0);
}

vec2 OctahedronEncode(vec3 n) {
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0.0) {
        n.xy = (1.0 - abs(n.yx)) * SignNotZero(n.xy);
    }
    return n.xy;
}

vec4 sampleMaterial(sampler2D image, vec2 uv, bool rayMrt) {
    // Match the existing RT material contract; conventional raster keeps mip selection.
    return rayMrt ? textureLod(image, uv, 0.0) : texture(image, uv);
}
void main() {
    bool rgbEmissionBuffer=fragMaterialData.w<=-1.0;
    float instanceEmissive=rgbEmissionBuffer?-fragMaterialData.w-1.0:fragMaterialData.w;
    float dissolve=uintBitsToFloat(modelVisualEffects.x);
    float emberEdge=0.0;
    if(dissolve>0.0){
        float noise=MikanDissolveNoise(fragPosition*5.0);
        float cut=dissolve*1.18-0.09;
        if(noise<cut)discard;
        emberEdge=1.0-smoothstep(0.0,0.12,abs(noise-cut));
    }

    if(subMeshAlpha.w<-.5){
        // Source LDR unlit texture + tint + projected texture + vertex rim.
        // binding 1 is the profile's secondary texture, not a normal map.
        vec4 base=texture(albedoTexture,fragTexCoord);base.rgb*=fragAlbedoColor.rgb;
        vec3 caustic=texture(normalTexture,authoredUv).rgb*subMeshAlpha.rgb*authoredVertex.w;
        if(subMeshAlpha.w< -2.5&&subMeshAlpha.w> -4.5){
            vec3 lightmap=texture(normalTexture,authoredUv).rgb*2;
            outColor=vec4((base.rgb+authoredVertex.rgb)*lightmap,.25);
        }else
        outColor=vec4(base.rgb+subMeshEmissiveFactor.rgb+caustic+authoredVertex.rgb*subMeshBaseColorFactor.rgb,.25);
        outNormal=vec4(OctahedronEncode(normalize(fragNormal)),0,0);
        outMaterial=vec4(0,1,1,0);outMotionVector=vec4(fragMotionVector,0,0);
        outHiZOccluderDepth=vec4(gl_FragCoord.z);outRayMaterial=vec4(0);return;
    }

    bool rayMrt = subMeshBaseColorFactor.a < 0.0;
    uint colorDecode = rayMrt ? uint(-subMeshBaseColorFactor.a - 1.0) : 0u;
    vec3 albedo = fragAlbedoColor.rgb * subMeshBaseColorFactor.rgb; // 使用顶点着色器传递的颜色
    // The RGB-emission profile uses spec-linear glTF factors. The shared
    // G-buffer/lighting boundary remains gamma encoded, so encode the factor
    // rather than letting the later lighting decode raise it to power 2.2.
    if(rgbEmissionBuffer)albedo=pow(max(albedo,vec3(0)),vec3(1.0/2.2));
    
    float useAlbedoTexture = fragTextureFlags.y;
    float useNormalTexture = fragTextureFlags.x;
    float useEmissiveTexture = fragTextureFlags.z;
    // 是模型级（任一 subMesh 有 MR 纹理则全体为 1），无 MR 纹理的 subMesh 会采样 1x1 黑色占位
    // → roughness=0/metallic=0 光滑镜面。mrValid=0（无 MR 纹理/黑占位/加载失败）→ 不采样，
    // 用 CPU 材质参数（materialData / per-subMesh factor / 引擎默认 0.75 粗糙非金属）。
    float useMRTexture = subMeshMaterial.w;

    //   OPAQUE(0)   → 忽略 alpha，不 discard
    //   MASK(1)     → texColor.a < alphaCutoff 丢弃（镂空；alphaCutoff 默认 0.5）
    //   BLEND(2)    → 不 discard，输出真 alpha（半透明混合管线后续批次接入）
    //   未知(-1)    → 使用 0.5 作为导入资产的默认 alpha cutoff
    float alphaMode = subMeshAlpha.y;
    float outAlpha = 1.0;
    if (useAlbedoTexture > 0.5) {
        vec4 texColor = sampleMaterial(albedoTexture, fragTexCoord, rayMrt);
        vec3 sampledRgb=texColor.rgb;
        if ((colorDecode & 1u) != 0u)
            texColor.rgb = mix(pow((max(texColor.rgb,vec3(0))+.055)/1.055,vec3(2.4)),texColor.rgb/12.92,lessThanEqual(texColor.rgb,vec3(.04045)));
        if (alphaMode > 1.5) {
            // BLEND
            albedo = texColor.rgb * fragAlbedoColor.rgb * subMeshBaseColorFactor.rgb;
            outAlpha = texColor.a * fragAlbedoColor.a;
        } else if (alphaMode > 0.5) {
            // MASK：alphaCutoff 镂空
            if (texColor.a < subMeshAlpha.x) {
                discard;
            }
            albedo = texColor.rgb * fragAlbedoColor.rgb * subMeshBaseColorFactor.rgb;
        } else if (alphaMode < -0.5) {
            // Imported assets without an explicit alpha mode use a 0.5 cutoff.
            if (texColor.a < 0.5) {
                discard;
            }
            albedo = texColor.rgb * fragAlbedoColor.rgb * subMeshBaseColorFactor.rgb;
        } else {
            // OPAQUE（glTF 规范）：alpha 忽略
            albedo = texColor.rgb * fragAlbedoColor.rgb * subMeshBaseColorFactor.rgb;
        }
        if(rgbEmissionBuffer){
            // Decode only the colour texture; factors and instance tint are
            // already linear. Preserve the hybrid sampler's automatic sRGB
            // decode when that optional path supplies a linear texture value.
            vec3 textureLinear=rayMrt&&(colorDecode&1u)==0u?sampledRgb:
                pow(max(sampledRgb,vec3(0)),vec3(2.2));
            vec3 linearAlbedo=textureLinear*fragAlbedoColor.rgb*subMeshBaseColorFactor.rgb;
            albedo=pow(max(linearAlbedo,vec3(0)),vec3(1.0/2.2));
        }
    }
    
    uint marker=modelVisualEffects.y;
    vec3 markerColor=vec3(float(marker&255u),float((marker>>8)&255u),float((marker>>16)&255u))/255.0;
    albedo=mix(albedo,markerColor,float((marker>>24)&63u)/63.0);
    vec3 diagnosticAlbedo=albedo;
    vec3 N = normalize(fragNormal);
    
    if (useNormalTexture > 0.5) {
        vec3 tangent = normalize(fragTangent);
        vec3 bitangent = normalize(fragBitangent);
        mat3 TBN = mat3(tangent, bitangent, N);
        
        vec3 normalSample = sampleMaterial(normalTexture, fragTexCoord, rayMrt).rgb;
        vec3 n = normalSample * 2.0 - 1.0;
        // BC5 打包法线（RG 只有 xy，B 通道无数据）：重建 z。
        // Reconstruct the missing Z component used by two-channel normal maps.
        n.z = sqrt(max(0.0, 1.0 - n.x * n.x - n.y * n.y));
        N = normalize(TBN * n);
    }
    // 会错误受光/反照率朝向颠倒，叶片类单面几何背面发白）。翻转最终 N（含法线贴图结果）。
    if (subMeshAlpha.z > 0.5 && !gl_FrontFacing) N = -N;
    
    if (useEmissiveTexture > 0.5 && !rayMrt && !rgbEmissionBuffer) {
        // 自发光：发光色直接并入 albedo（Bistro 发光体 BaseColor 黑，Emissive 贴图提供颜色）
        // 强度 = fragMaterialData.w（emissiveIntensity）；材质无自发光纹理时该分支不执行
        vec3 emissiveColor = texture(emissiveTexture, fragTexCoord).rgb;
        albedo += emissiveColor * max(instanceEmissive, 1.0);
    }

    // 粗糙度/金属度：有纹理用纹理值，无纹理用 CPU 材质参数（写入 MRT 材质附件）
    float metallic = fragMaterialData.x >= 0.0 ? fragMaterialData.x : (subMeshMaterial.x >= 0.0 ? subMeshMaterial.x : 0.0);
    float roughness = fragMaterialData.y >= 0.0 ? fragMaterialData.y : (subMeshMaterial.y >= 0.0 ? subMeshMaterial.y : 1.0);
    float ao = fragMaterialData.z >= 0.0 ? fragMaterialData.z : (subMeshMaterial.z >= 0.0 ? subMeshMaterial.z : 1.0);
    float emissiveStrength = rgbEmissionBuffer?0.0:instanceEmissive;
    if (useMRTexture > 0.5) {
        // （DamagedHelmet 面罩 = 黑色金属——F0=albedo 黑 → 反射物理弱；metallic 通道读值正常）
        // 已恢复 useMRTexture 条件（无纹理模型不采样）
        // factor = subMeshMaterial（glTF factor）> 材质组件 > 1.0（glTF 规范默认）
        float metalFactor = subMeshMaterial.x >= 0.0 ? subMeshMaterial.x : (fragMaterialData.x >= 0.0 ? fragMaterialData.x : 1.0);
        float roughFactor = subMeshMaterial.y >= 0.0 ? subMeshMaterial.y : (fragMaterialData.y >= 0.0 ? fragMaterialData.y : 1.0);
        float roughSample = sampleMaterial(roughnessTexture, fragTexCoord, rayMrt).g;
        float metalSample = sampleMaterial(metallicTexture, fragTexCoord, rayMrt).b;
        roughness = clamp(roughSample * roughFactor, 0.0, 1.0);
        metallic = clamp(metalSample * metalFactor, 0.0, 1.0);
    }
    // Negative submesh AO encodes the optional imported texture strength.
    // Old models retain a uniform false branch and never issue this texture read.
    if(subMeshMaterial.z<=-2.0){
        float strength=clamp(-subMeshMaterial.z-2.0,0.0,1.0);
        ao*=mix(1.0,sampleMaterial(aoTexture,fragTexCoord,rayMrt).r,strength);
    }
    // 材质附件是 R8G8B8A8_UNORM（8bit），此处 ×3 会被 clamp 到 1（曾实测无效）
    if (useEmissiveTexture > 0.5 && !rgbEmissionBuffer) {
        emissiveStrength = max(emissiveStrength, dot(texture(emissiveTexture, fragTexCoord).rgb, vec3(0.299, 0.587, 0.114)));
    }

    // G-buffer 主颜色的 alpha 当前不参与混合：0.5~0.75 编码显式漫反射透射系数。
    // alpha-mask + 双面只代表薄片几何，不隐式开启透射；没有 KHR 透射扩展时保持 0.0。
    // 只给 MASK 薄片保留标记，OPAQUE 双面实体仍是普通不透明 PBR。
    float thinSheetTag = 1.0;
    if (subMeshAlpha.z > 0.5 && alphaMode > 0.5 && alphaMode < 1.5) {
        thinSheetTag = 0.5 + 0.25 * clamp(subMeshAlpha.w, 0.0, 1.0);
    }
    // Reserve the otherwise unused opaque color-alpha band [1/255,51/255]
    // for a burn edge. The lighting pass adds its independent linear-HDR ember
    // after PBR instead of tinting albedo or replacing material emission.
    float effectTag=dissolve>0.0?(1.0+50.0*emberEdge)/255.0:thinSheetTag;
    uint debugView=marker>>30;
    if(debugView>0u){
        // Deferred lighting decodes G-buffer RGB from gamma. Diagnostics are
        // source linear values, so encode them before its existing unlit tag.
        vec3 debugLinear=debugView==1u?pow(max(diagnosticAlbedo,vec3(0)),vec3(2.2)):
            debugView==2u?N*.5+.5:vec3(metallic,roughness,ao);
        albedo=pow(max(debugLinear,vec3(0)),vec3(1.0/2.2));effectTag=.25;
    }
    outColor = vec4(albedo, effectTag);
    outNormal = vec4(OctahedronEncode(N), 0.0, 0.0);   // R16G16_SNORM 八面体编码：完整世界法线含朝向（32bit）
    outMaterial = vec4(metallic, roughness, ao, emissiveStrength);
    vec3 emission = max(subMeshEmissiveFactor.rgb, vec3(0.0)) * 128.0;
    if(useEmissiveTexture > 0.5){
        vec3 encoded=sampleMaterial(emissiveTexture, fragTexCoord, rayMrt).rgb;
        if((colorDecode & 2u) != 0u)encoded=mix(pow((max(encoded,vec3(0))+.055)/1.055,vec3(2.4)),encoded/12.92,lessThanEqual(encoded,vec3(.04045)));
        emission *= encoded;
    }
    emission += albedo * max(instanceEmissive, 0.0) * 128.0;
    // This is a floating-point attachment: zero transmission stays exactly zero.
    float transmission = subMeshAlpha.w > 0.0 ? clamp(subMeshAlpha.w, 0.35, 1.0) : (alphaMode > 1.5 ? 0.9 : 0.0);
    bool mirror = fragMaterialData.x >= 0.999 && fragMaterialData.y <= 0.001;
    outRayMaterial = vec4(emission, mirror ? -1.0 : transmission);
    // Divide after perspective-correct interpolation, not at vertices: clipped
    // triangles can have vertices arbitrarily close to the camera plane.
    vec2 motion = fragPreviousClip.w > 1e-6 && fragCurrentClip.w > 1e-6
        ? (fragCurrentClip.xy / fragCurrentClip.w - fragPreviousClip.xy / fragPreviousClip.w) * 0.5
        : vec2(0.0);
    outMotionVector=vec4(motion,0,0);
    if(rgbEmissionBuffer){
        vec3 sourceEmission=max(subMeshEmissiveFactor.rgb,vec3(0));
        if(useEmissiveTexture>0.5){
            vec3 encoded=sampleMaterial(emissiveTexture,fragTexCoord,rayMrt).rgb;
            // The established model descriptors contain gamma-encoded RGB;
            // preserve the source's 2.2 conversion before applying HDR factors.
            sourceEmission*=pow(max(encoded,vec3(0)),vec3(2.2));
        }
        sourceEmission+=pow(max(diagnosticAlbedo,vec3(0)),vec3(2.2))*max(instanceEmissive,0.0);
        outMotionVector=vec4(sourceEmission,1.0);
    }
    // Keep the Hi-Z source independent from the main depth attachment so
    // grass can still contribute to AO/post-processing depth without becoming
    // a terrain-MDI occluder.
    // BLEND materials do not fully occlude the grass behind them.
    outHiZOccluderDepth = vec4(alphaMode > 1.5 ? 1.0 : clamp(gl_FragCoord.z, 0.0, 1.0), 0.0, 0.0, 0.0);
}

#include "../common/triangle_debug_end.glsl"
