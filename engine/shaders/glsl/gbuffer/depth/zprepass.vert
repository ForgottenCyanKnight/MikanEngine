#version 450

// z-prepass 顶点着色器（subpass 0，depth-only）——与 model.vert 相同的蒙皮+顶点变换，仅输出 gl_Position
// 目的：提前写深度，MRT 几何阶段（subpass 1）被遮挡片元在 fragment shader 前被深度测试剔除，
// 减少 G-Buffer 多附件写入的 overdraw（几何 shader 含 discard 关键字禁用 early-z，z-prepass 无 discard 可早期剔除）

// 为 Adreno GPU 强制使用高精度
precision highp float;
precision highp int;

layout(std140, binding = 7) uniform ModelFrame {
    mat4 projView;
    mat4 prevProjView;
    vec3 cameraPosition;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inNormal;      // 压缩：SNORM int8 → 驱动自动归一化 -1..1
layout(location = 2) in vec2 inTexCoord;    // 压缩：HALF float
layout(location = 3) in vec4 inTangent;     // 压缩：xyz=切线方向(SNORM) + w=±1 手性
layout(location = 4) in uvec4 inBoneIDs;   // 压缩：UINT8 ×4
layout(location = 5) in vec4 inBoneWeights;// 压缩：UNORM ×4 → 驱动自动归一化 0..1


// alpha test 需要：UV + textureFlags（model_zprepass.frag 采样 albedo 做 discard）
layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) out vec4 fragTextureFlags;
layout(location = 2) out vec3 fragWorldPosition;
layout(location = 3) flat out float fragDissolve;

// 骨骼蒙皮矩阵（与 model.vert 一致：UBO 固定 256）
#define MAX_BONES 256
layout(binding = 4) uniform BoneMatricesUBO { mat4 bones[MAX_BONES]; } boneData;
layout(std430, binding = 6) readonly buffer SharedBonePaletteBuffer { mat4 bones[]; } sharedBoneData;


struct ModelInstance {
 mat4 model;mat4 prevModel;vec4 albedoColor;vec4 materialData;vec4 textureFlags;uvec4 skinData;
};
layout(std430, set = 1, binding = 0) readonly buffer ModelInstances {ModelInstance instances[];};
#define inModel instances[gl_InstanceIndex].model
#define inPrevModel instances[gl_InstanceIndex].prevModel
#define inAlbedoColor instances[gl_InstanceIndex].albedoColor
#define inMaterialData instances[gl_InstanceIndex].materialData
#define inTextureFlags instances[gl_InstanceIndex].textureFlags
#define inSkinData instances[gl_InstanceIndex].skinData

void main() {
    vec3 skinPos = inPosition;
    float totalWeight = inBoneWeights.x + inBoneWeights.y + inBoneWeights.z + inBoneWeights.w;
    if (totalWeight > 0.001) {
        ivec4 skinIds = clamp(ivec4(inBoneIDs), ivec4(0), ivec4(MAX_BONES - 1));
        mat4 skinMat = mat4(0.0);
        if (inBoneWeights.x > 0.0) skinMat += inBoneWeights.x * (inSkinData.y != 0u ? sharedBoneData.bones[inSkinData.x + uint(skinIds.x)] : boneData.bones[skinIds.x]);
        if (inBoneWeights.y > 0.0) skinMat += inBoneWeights.y * (inSkinData.y != 0u ? sharedBoneData.bones[inSkinData.x + uint(skinIds.y)] : boneData.bones[skinIds.y]);
        if (inBoneWeights.z > 0.0) skinMat += inBoneWeights.z * (inSkinData.y != 0u ? sharedBoneData.bones[inSkinData.x + uint(skinIds.z)] : boneData.bones[skinIds.z]);
        if (inBoneWeights.w > 0.0) skinMat += inBoneWeights.w * (inSkinData.y != 0u ? sharedBoneData.bones[inSkinData.x + uint(skinIds.w)] : boneData.bones[skinIds.w]);
        skinPos = (skinMat * vec4(inPosition, 1.0)).xyz;
    }

    vec4 worldPos = inModel * vec4(skinPos, 1.0);
    gl_Position = pc.projView * worldPos;

    // alpha test 需要：UV + textureFlags（model_zprepass.frag 采样 albedo 做 discard）
    fragTexCoord = inTexCoord;
    fragTextureFlags = inTextureFlags;
    fragWorldPosition = worldPos.xyz;
    fragDissolve = uintBitsToFloat(inSkinData.z);
}
