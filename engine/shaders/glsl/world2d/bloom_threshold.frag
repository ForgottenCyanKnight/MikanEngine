#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
layout(binding=0) uniform sampler2D image;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){vec3 c=texture(image,uv).rgb;float b=max(c.r,max(c.g,c.b)),threshold=pc.p[0].x,knee=threshold*.5;float soft=clamp(b-threshold+knee,0,2*knee);soft=soft*soft/max(.0001,4*knee);result=vec4(c*max(soft,b-threshold)/max(.0001,b),1);}
