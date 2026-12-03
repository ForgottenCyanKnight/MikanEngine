#version 450

// 输出光源空间 gl_Position（投影深度测试）+ 世界位置（fragment 算线性深度 dist/range）
// push constant 与 zprepass 兼容（projView @0；lightPosRange @64 供 fragment 用）

// 为 Adreno GPU 强制使用高精度
precision highp float;
precision highp int;

layout(push_constant) uniform PushConstants {
    mat4 projView;
    vec4 lightPosRange;   // xyz = 光源世界位置，w = range
    vec4 subMeshAlpha;    // Shared 96B layout; alpha masking is fragment-only.
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in uvec4 inBoneIDs;
layout(location = 5) in vec4 inBoneWeights;


layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec2 vTexCoord;
layout(location = 2) flat out vec4 vTextureFlags;
layout(location = 3) flat out float vDissolve;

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
    vWorldPos = worldPos.xyz;
    vTexCoord = inTexCoord;
    vTextureFlags = inTextureFlags;
    vDissolve = uintBitsToFloat(inSkinData.z);
}
