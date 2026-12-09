#version 450
#extension GL_GOOGLE_include_directive : require
#include "water_target_mask.glsl"

precision highp float;

layout(push_constant) uniform WaterPushConstants {
    mat4 projView;
    vec4 cameraPosition;
    vec2 facePageOrigin;
} pc;

layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) flat in vec3 inWorldNormal;
layout(location = 0) out vec4 outTarget;

void main() {
    float distanceToCamera = distance(inWorldPosition, pc.cameraPosition.xyz);
    // Voxel normals are on the six axes. The negative-Z pole folds to (1, 1).
    vec2 oct = inWorldNormal.z < 0.0 ? vec2(1.0) : inWorldNormal.xy;
    outTarget = vec4(WATER_TARGET_VOXEL, distanceToCamera, oct);
}
