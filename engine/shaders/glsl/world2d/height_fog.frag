#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
layout(binding=0) uniform sampler2D scene;
layout(binding=1) uniform sampler2D depth;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
float Hash(vec2 p){return fract(sin(dot(p,vec2(127.1,311.7)))*43758.5453);}
float Noise(vec2 p){vec2 i=floor(p),f=fract(p);f=f*f*(3-2*f);return mix(mix(Hash(i),Hash(i+vec2(1,0)),f.x),mix(Hash(i+vec2(0,1)),Hash(i+1),f.x),f.y);}
void main(){vec3 color=texture(scene,uv).rgb;float d=texture(depth,uv).r;
 // The artistic low mist never whitens the sky.
 if(d>.99999){result=vec4(color,1);return;}
 vec4 eye=camera.invProj*vec4(uv*2-1,d,1);eye/=eye.w;vec3 world=(camera.invView*eye).xyz;
 vec3 origin=camera.cameraPos.xyz,ray=world-origin;float distance=length(ray);ray/=max(.001,distance);
 float near=pc.p[1].w,far=min(distance,pc.p[1].z),opticalDepth=0;
 if(far>near){float step=(far-near)/12;
  for(int i=0;i<12;++i){float travel=near+(i+.5)*step;vec3 position=origin+ray*travel;float height=position.y-pc.p[1].x;
   float band=1-smoothstep(pc.p[2].x*.55,pc.p[2].x,height);
   float density=pc.p[0].w*exp(-max(0,height)/max(.02,pc.p[1].y))*band;
   float noise=Noise(position.xz*pc.p[2].y+vec2(pc.frameInfo.y*.025,0));density*=mix(1,noise*2,pc.p[2].z);
   opticalDepth+=density*step*smoothstep(near,near+2,travel);
  }
 }
 float opacity=min(1-exp(-opticalDepth),pc.p[2].w);
 result=vec4(mix(color,DecodeSRGB(pc.p[0].rgb),opacity),1);
}
