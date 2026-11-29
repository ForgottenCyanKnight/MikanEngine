#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
layout(binding=0) uniform sampler2D sharp;
layout(binding=1) uniform sampler2D blurred;
layout(binding=2) uniform sampler2D depth;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){float coc=clamp((ViewDepth(texture(depth,uv).r)-pc.p[0].x)/max(.001,pc.p[0].y-pc.p[0].x),0,1);result=vec4(mix(texture(sharp,uv).rgb,texture(blurred,uv).rgb,coc),1);}
