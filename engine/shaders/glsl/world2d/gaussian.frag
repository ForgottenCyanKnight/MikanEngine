#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
layout(binding=0) uniform sampler2D image;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){vec2 d=pc.p[0].xy*pc.p[0].z/vec2(textureSize(image,0));vec3 c=texture(image,uv).rgb*.227027027;
 c+=(texture(image,uv+d*1.384615).rgb+texture(image,uv-d*1.384615).rgb)*.316216216;
 c+=(texture(image,uv+d*3.230769).rgb+texture(image,uv-d*3.230769).rgb)*.070270270;result=vec4(c,1);}
