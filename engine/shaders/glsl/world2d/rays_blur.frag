#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
layout(binding=0) uniform sampler2D image;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){vec2 sampleUV=uv,offset=pc.p[0].x*(SunUV()-uv);vec3 sum=vec3(0);int count=clamp(int(pc.p[0].y),1,128);for(int i=0;i<count;i++){sum+=texture(image,sampleUV).rgb;sampleUV+=offset;}result=vec4(sum/count,1);}
