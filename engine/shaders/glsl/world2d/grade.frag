#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
layout(binding=0) uniform sampler2D scene;
layout(binding=1) uniform sampler2D colorLut;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){
 vec3 color=clamp(texture(scene,uv).rgb,0,1);float size=pc.p[0].x;
 vec3 cell=color*(size-1);float slice=floor(cell.b);
 vec2 position=vec2((slice*size+cell.r+.5)/(size*size),(cell.g+.5)/size);
 vec3 a=textureLod(colorLut,position,0).rgb;
 position.x+=1/size;vec3 b=textureLod(colorLut,position,0).rgb;
 result=vec4(EncodeSRGB(mix(a,b,fract(cell.b))),1);
}
