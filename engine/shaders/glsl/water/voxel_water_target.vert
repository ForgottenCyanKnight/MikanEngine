#version 450
#extension GL_GOOGLE_include_directive : require
#include "../gbuffer/voxel/voxel_world_face.glsl"

layout(push_constant) uniform WaterPushConstants {
    mat4 projView;
    vec4 cameraPosition;
    vec2 facePageOrigin;
} pc;

layout(location = 0) in vec3 aPos;
layout(location = 1) in uint aPackedPosition;
layout(location = 2) in uint aPackedData;

layout(location = 0) out vec3 outWorldPosition;
layout(location = 1) flat out vec3 outWorldNormal;

void main() {
    int face = int(aPackedData & 0xFFu);
    vec3 position = aPos * vec3(unpackSizeFromPacked(aPackedData), 1.0);
    outWorldPosition = unpackFaceCenter(aPackedPosition, pc.facePageOrigin) + rotatePosition(face, position);
    outWorldNormal = faceNormals[face];
    gl_Position = pc.projView * vec4(outWorldPosition, 1.0);
}
