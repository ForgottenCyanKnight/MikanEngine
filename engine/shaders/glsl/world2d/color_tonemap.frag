#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
#include "aces_display.glsl"
layout(binding=0) uniform sampler2D scene;
layout(binding=1) uniform sampler2D bloom;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){
 vec3 c=max(vec3(0),texture(scene,uv).rgb+texture(bloom,uv).rgb*pc.p[0].x);
 vec2 distance=abs(uv-pc.p[2].xy)*pc.p[1].w;
 if(pc.p[2].w>.5)distance.x*=float(textureSize(scene,0).x)/textureSize(scene,0).y;
 float factor=pow(clamp(1-dot(distance,distance),0,1),max(.001,pc.p[2].z));
 c*=mix(pc.p[1].rgb,vec3(1),factor);c*=exp2(pc.p[0].z);
 if(pc.p[0].y>1.5)c=AcesDisplay(c);
 result=vec4(clamp(c,0,1),1);
}
