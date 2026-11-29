#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
// Project-authored look based on the accepted 0.1.1 pipeline. This deliberately
// uses its original split-tone / fitted film curve order, not URP equivalence.
layout(binding=0) uniform sampler2D scene;
layout(binding=1) uniform sampler2D bloom;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
vec3 SoftLight(vec3 a,vec3 b){vec3 lo=2*a*b+a*a*(1-2*b),hi=sqrt(max(a,vec3(0)))*(2*b-1)+2*a*(1-b);return mix(lo,hi,step(vec3(.5),b));}
void main(){
 vec3 c=max(vec3(0),texture(scene,uv).rgb+texture(bloom,uv).rgb*pc.p[0].x);
 c*=exp2(pc.p[2].w);
 vec3 gamma=pow(c,vec3(1/2.2));float t=clamp(dot(clamp(gamma,0,1),vec3(.2126,.7152,.0722))+pc.p[0].y,0,1);
 gamma=SoftLight(gamma,mix(vec3(.5),pc.p[1].rgb,1-t));gamma=SoftLight(gamma,mix(vec3(.5),pc.p[2].rgb,t));
 c=pow(max(gamma,vec3(0)),vec3(2.2));c=(c*(2.51*c+.03))/(c*(2.43*c+.59)+.14);
 if(pc.p[1].w>0){
  // Normalize the fitted shoulder's asymptote, preserving bright detail instead
  // of hard clipping. A small anchored sigmoid opens the midtone separation.
  c=clamp(c/(2.51/2.43),0,.999999);
  float contrast=pc.p[1].w,anchor=pow(.18/(1-.18),contrast-1);
  vec3 odds=pow(c/max(vec3(1e-6),1-c),vec3(contrast));c=odds/(odds+anchor);
 }else c=clamp(c,0,1);
 vec2 d=abs(uv-.5)*pc.p[0].z*3;float vignette=pow(clamp(1-dot(d,d),0,1),max(.001,pc.p[0].w*5));
 result=vec4(EncodeSRGB(c)*vignette,1);
}
