#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
#include "procedural_sky.glsl"
layout(binding=0) uniform sampler2D scene;
layout(binding=1) uniform sampler2D depth;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){vec3 c=texture(scene,uv).rgb;float d=texture(depth,uv).r;
 if(d>.99999){vec4 ray=camera.invProj*vec4(uv*2-1,1,1);vec3 direction=normalize(mat3(camera.invView)*(ray.xyz/ray.w));
  c=ProceduralSky(direction,normalize(pc.sunDir.xyz));
 }result=vec4(c,1);
}
