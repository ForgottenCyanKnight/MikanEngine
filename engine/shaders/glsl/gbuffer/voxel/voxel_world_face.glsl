#ifndef MIKAN_VOXEL_WORLD_FACE_GLSL
#define MIKAN_VOXEL_WORLD_FACE_GLSL

// Chunk::PackedFaceInstance: X11, biased Y10, Z11 in half-cell units.
vec3 unpackFaceCenter(uint packedPosition, vec2 pageOrigin) {
    vec3 units = vec3(packedPosition & 2047u,
                     int((packedPosition >> 11u) & 1023u) - 8,
                     packedPosition >> 21u);
    return units * 0.5 + vec3(pageOrigin.x, 0.0, pageOrigin.y);
}

vec2 unpackSizeFromPacked(uint packedData) {
    float sizeX = 1.0 + float((packedData >> 24) & 0xF);
    float sizeY = 1.0 + float((packedData >> 28) & 0xF);
    return vec2(sizeX, sizeY);
}

vec3 rotatePosition(int faceIndex, vec3 pos) {
    switch (faceIndex) {
        case 0: return pos;                         // Z+
        case 1: return vec3(-pos.x, pos.y, -pos.z);  // Z-
        case 2: return vec3(-pos.z, pos.y, pos.x);   // X-
        case 3: return vec3(pos.z, pos.y, -pos.x);   // X+
        case 4: return vec3(pos.x, -pos.z, -pos.y);  // Y+
        case 5: return vec3(pos.x, pos.z, pos.y);    // Y-
        default: return pos;
    }
}

bool voxelWorldIsCrossPlant(uint blockType) {
    return blockType == 13u || blockType == 14u;
}

vec3 voxelWorldFaceVertex(int faceIndex, uint blockType, vec3 vertex, vec2 faceSize) {
    vec3 scaled = vertex * vec3(faceSize, 1.0);
    vec3 rotated = rotatePosition(faceIndex, scaled);
    if (voxelWorldIsCrossPlant(blockType)) {
        vec2 p = faceIndex > 0 ? scaled.zx : scaled.xz;
        rotated.xz = mat2(0.7071, 0.7071, -0.7071, 0.7071) * p * 1.41414;
    }
    return rotated;
}

vec2 voxelWorldFaceUV(int vertexIndex) {
    return vec2(vertexIndex % 2, 1.0 - float((vertexIndex / 2) % 2));
}

const vec3 faceNormals[6] = vec3[6](
    vec3(0.0, 0.0, 1.0),
    vec3(0.0, 0.0, -1.0),
    vec3(-1.0, 0.0, 0.0),
    vec3(1.0, 0.0, 0.0),
    vec3(0.0, 1.0, 0.0),
    vec3(0.0, -1.0, 0.0)
);

#endif
