#ifndef MIKAN_VOXEL_WORLD_ATLAS_GLSL
#define MIKAN_VOXEL_WORLD_ATLAS_GLSL

const int voxelAtlasSize = 16;
const float voxelAtlasTileSize = 1.0 / float(voxelAtlasSize);
const float voxelAtlasTilePadding = 0.5 * voxelAtlasTileSize;
const float voxelAtlasTileSpan = 1.0 - 2.0 * voxelAtlasTilePadding;
const float voxelAtlasAlphaCutoff = 0.1;

vec4 sampleVoxelWorldAtlas(sampler2D atlas, int textureID, vec2 unwrappedUV, bool crossPlant) {
    ivec2 tile = ivec2(textureID % voxelAtlasSize, textureID / voxelAtlasSize);
    vec2 tileUV = voxelAtlasTilePadding + fract(unwrappedUV) * voxelAtlasTileSpan;
    vec2 atlasUV = (vec2(tile) + tileUV) * voxelAtlasTileSize;
    // Unwrapped gradients keep repeated tile boundaries from inflating the mip level.
    vec2 dx = dFdx(unwrappedUV) * (voxelAtlasTileSpan * voxelAtlasTileSize);
    vec2 dy = dFdy(unwrappedUV) * (voxelAtlasTileSpan * voxelAtlasTileSize);
    return crossPlant ? textureLod(atlas, atlasUV, 0.0) : textureGrad(atlas, atlasUV, dx, dy);
}

#endif
