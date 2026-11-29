#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
layout(binding=0) uniform sampler2D scene;
layout(binding=1) uniform sampler2D depth;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){vec3 color=texture(scene,uv).rgb;float farDistance=ViewDepth(1.0);float linearDepth=ViewDepth(texture(depth,uv).r)/farDistance;
 float mask=smoothstep(pc.p[0].x,1,linearDepth)*clamp(pc.p[0].y-distance(SunUV(),uv),0,1);float luminance=dot(color,vec3(.2126,.7152,.0722));result=vec4(vec3(luminance*mask),1);}
