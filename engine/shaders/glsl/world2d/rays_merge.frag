#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
layout(binding=0) uniform sampler2D scene;
layout(binding=1) uniform sampler2D rays;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){result=vec4(texture(scene,uv).rgb+texture(rays,uv).rgb*pc.p[0].rgb*pc.p[0].a,1);}
