#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../common/triangle_debug_begin.glsl"
#extension GL_GOOGLE_include_directive : require
#include "voxel_surface.glsl"

precision highp float;
precision highp int;

layout(location = 0) in vec3 fragPosition;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec4 fragAlbedoColor;
layout(location = 3) in vec4 fragMaterialData;
layout(location = 4) in vec2 fragMotionVector;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outMaterial;
layout(location = 3) out vec4 outMotionVector;
#ifdef MIKAN_MOBILE_MRT
vec4 outHiZOccluderDepth;
#else
layout(location = 4) out vec4 outHiZOccluderDepth;
#endif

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

void main() {
    vec3 albedo = voxSurfaceColor(fragAlbedoColor.rgb);
    vec3 N = normalize(fragNormal);
    
    outColor = vec4(albedo, 1.0);
    outNormal = vec4(OctahedronEncode(N), 0.0, 0.0);
    outMotionVector = vec4(fragMotionVector, 0.0, 0.0);
    // Material MRT: metallic, roughness, material AO, emissive strength.
    outMaterial = voxSurfaceMaterial();
    outHiZOccluderDepth = vec4(clamp(gl_FragCoord.z, 0.0, 1.0), 0.0, 0.0, 0.0);
}

#define TRIANGLE_DEBUG_PRIMITIVE (surfaceQuad * 2u + (uint(gl_PrimitiveID) & 1u))
#include "../../common/triangle_debug_end.glsl"
