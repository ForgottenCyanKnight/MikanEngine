#version 450
#extension GL_GOOGLE_include_directive : require
#include "../gbuffer/voxel/voxel_world_face.glsl"

layout(push_constant) uniform PushConstants {
    mat4 shadowMatrix;
    vec2 facePageOrigin;
} pc;

layout(location = 0) in vec3 aPos;
layout(location = 1) in uint aPackedPosition;
layout(location = 2) in uint aPackedData;

layout(location = 0) out vec2 outUV;
layout(location = 1) flat out int outTextureIndex;
layout(location = 2) flat out uint outCrossPlant;

void main() {
    int faceIndex = int(aPackedData & 0xFFu);
    uint blockType = (aPackedData >> 8u) & 0xFFu;
    vec2 faceSize = unpackSizeFromPacked(aPackedData);
    vec3 worldPos = voxelWorldFaceVertex(faceIndex, blockType, aPos, faceSize)
                  + unpackFaceCenter(aPackedPosition, pc.facePageOrigin);
    gl_Position = pc.shadowMatrix * vec4(worldPos, 1.0);
    outUV = voxelWorldFaceUV(gl_VertexIndex) * faceSize;
    outTextureIndex = int((aPackedData >> 16u) & 0xFFu);
    outCrossPlant = uint(voxelWorldIsCrossPlant(blockType));
}
