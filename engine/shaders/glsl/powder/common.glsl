// Shared ABI with GpuPowderSimulation::Push. Vulkan 1.0 / SPIR-V 1.0.
layout(push_constant) uniform Parameters {
    uint width, height, tick, phase, mode, material;
    float ax, ay, bx, by, radius;
    uint seed, offsetX, offsetY, extentX, extentY;
    uint fieldWidth, fieldHeight, fieldRead, forceMode;
    float windX, windY, forceX, forceY;
    float forceDX, forceDY, forceRadius, forceStrength;
    uint showFlow, fieldStage;
    float dt;
    float interpolation;
} pc;
layout(std430, set=0, binding=0) buffer Cells { uint cells[]; };
struct FieldCell { vec4 flow; vec4 matter; };
layout(std430, set=0, binding=3) buffer Field { FieldCell field[]; };
layout(std430, set=0, binding=4) readonly buffer Snapshot { uint snapshot[]; };
uint fieldCount() { return pc.fieldWidth*pc.fieldHeight; }
uint fieldIndex(ivec2 p) { p=clamp(p,ivec2(0),ivec2(pc.fieldWidth,pc.fieldHeight)-1);return uint(p.y)*pc.fieldWidth+uint(p.x); }
FieldCell readField(ivec2 p) { return field[pc.fieldRead*fieldCount()+fieldIndex(p)]; }
void writeField(ivec2 p,FieldCell value) { field[(1u-pc.fieldRead)*fieldCount()+fieldIndex(p)]=value; }
vec2 windAt(ivec2 p) { return readField(p/8).flow.xy; }
vec2 forceAt(vec2 p) {
    if(pc.forceMode==0u)return vec2(0);
    vec2 delta=p-vec2(pc.forceX,pc.forceY);float distanceFromForce=length(delta);
    float weight=pow(max(0.,1.-distanceFromForce/max(pc.forceRadius,1.)),2.);
    vec2 direction=delta/max(distanceFromForce,1.);
    if(pc.forceMode==1u)direction=vec2(pc.forceDX,pc.forceDY);
    else if(pc.forceMode==2u)direction=vec2(-direction.y,direction.x);
    else if(pc.forceMode==3u)direction=-direction;
    return direction*weight*pc.forceStrength;
}
bool fixedType(uint t) { return t==3u || t==6u || t==8u || t==10u || t==12u || t==14u; }
bool liquidType(uint t) { return t==2u || t==4u || t==9u || t==11u; }
bool gasType(uint t) { return t==5u || t==7u || t==15u; }
uint hash32(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ (x >> 16); }
uint typeOf(uint v) { return v & 255u; }
uint makeCell(uint type, uint noise, uint life) { return type | ((noise & 255u) << 8) | (life << 16); }
bool border(ivec2 p) { return p.x == 0 || p.y == 0 || p.x == int(pc.width)-1 || p.y == int(pc.height)-1; }
