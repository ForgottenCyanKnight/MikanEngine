#version 450
#extension GL_GOOGLE_include_directive : require
#include "../gbuffer/voxel/voxel_world_atlas.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 1) flat in int inTextureIndex;
layout(location = 2) flat in uint inCrossPlant;
layout(binding = 0) uniform sampler2D textureAtlas;
layout(constant_id = 0) const bool alphaTest = false;

void main() {
    if (alphaTest &&
        sampleVoxelWorldAtlas(textureAtlas, inTextureIndex, inUV, inCrossPlant != 0u).a < voxelAtlasAlphaCutoff) {
        discard;
    }
}
