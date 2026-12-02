#version 450

precision highp float;
precision highp int;

layout(std140,binding=7) uniform ModelFrame {
    mat4 projView;mat4 prevProjView;vec3 cameraPosition;vec2 taaJitter;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inNormal;      // 压缩：SNORM int8 → 驱动归一化 -1..1
layout(location = 2) in vec2 inTexCoord;    // 压缩：HALF
layout(location = 3) in vec4 inTangent;     // 压缩：xyz 方向 + w 手性（Bitangent 不再存储，推导）


layout(location = 0) out vec3 fragPosition;
layout(location = 1) out vec3 fragNormal;
layout(location = 2) out highp vec2 fragTexCoord;
layout(location = 3) out vec3 fragTangent;
layout(location = 4) out vec3 fragBitangent;
layout(location = 5) out vec4 fragAlbedoColor;
layout(location = 6) out vec4 fragMaterialData;
layout(location = 7) out vec4 fragTextureFlags;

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
    gl_Position = pc.projView * inModel * vec4(inPosition, 1.0);
    fragPosition = vec3(inModel * vec4(inPosition, 1.0));
    
    mat3 normalMatrix = transpose(inverse(mat3(inModel)));
    // 解包压缩法线/切线 + 推导 bitangent（不再存储）
    vec3 normalV = normalize(inNormal.xyz);
    vec3 tangentV = normalize(inTangent.xyz);
    vec3 bitangentV = normalize(cross(normalV, tangentV)) * (inTangent.w >= 0.0 ? 1.0 : -1.0);
    fragNormal = normalize(normalMatrix * normalV);
    fragTangent = normalize(normalMatrix * tangentV);
    fragBitangent = normalize(normalMatrix * bitangentV);
    
    fragTexCoord = inTexCoord;
    fragAlbedoColor = inAlbedoColor;
    fragMaterialData = inMaterialData;
    fragTextureFlags = inTextureFlags;
}
