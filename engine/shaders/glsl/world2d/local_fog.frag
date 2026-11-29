#version 450
#extension GL_GOOGLE_include_directive : require
#include "post_common.glsl"
// Algorithm port of the user's Assets/Shaders/VolumetricFog.shader.
// Preserve source FBM, volume bounds and scattering; adapt camera/depth conventions.
layout(binding=0) uniform sampler2D scene;
layout(binding=1) uniform sampler2D depth;
layout(binding=9,std140) uniform Effect {vec4 data[8];} effect;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
vec3 Hash3(vec3 p){return fract(sin(vec3(dot(p,vec3(127.1,311.7,74.7)),dot(p,vec3(269.5,183.3,246.1)),dot(p,vec3(113.5,271.9,124.6))))*43758.5453123);}
float Noise(vec3 p){vec3 i=floor(p),f=fract(p);f=f*f*(3-2*f);float n[8];
 for(int z=0;z<2;++z)for(int y=0;y<2;++y)for(int x=0;x<2;++x)n[x+2*y+4*z]=dot(Hash3(i+vec3(x,y,z)),vec3(.33));
 return mix(mix(mix(n[0],n[1],f.x),mix(n[2],n[3],f.x),f.y),mix(mix(n[4],n[5],f.x),mix(n[6],n[7],f.x),f.y),f.z);}
float Fbm(vec3 p){float v=0,a=.5;for(int i=0;i<5;++i){v+=a*Noise(p);p*=2.03;a*=.5;}return v;}
void main(){vec3 color=texture(scene,uv).rgb;float rawDepth=texture(depth,uv).r;
 vec4 eye=camera.invProj*vec4(uv*2-1,rawDepth,1);eye/=eye.w;vec3 world=(camera.invView*eye).xyz;
 vec3 origin=camera.cameraPos.xyz,direction=normalize(world-origin),center=pc.p[1].w>.5?origin:pc.p[1].xyz,extents=max(pc.p[2].xyz,vec3(.001));
 vec3 reciprocal=vec3(1)/mix(direction,vec3(1e-6),lessThan(abs(direction),vec3(1e-6)));
 vec3 t1=(center-extents-origin)*reciprocal,t2=(center+extents-origin)*reciprocal;
 vec3 tn=min(t1,t2),tf=max(t1,t2);float near=max(0,max(tn.x,max(tn.y,tn.z))),far=min(tf.x,min(tf.y,tf.z));
 bool sky=rawDepth>.99999;float distance=sky?ViewDepth(1)*2:length(world-origin);far=min(far,distance);
 if(near>=far){result=vec4(color,1);return;}
 int count=clamp(int(pc.p[2].w),8,200);float step=(far-near)/count,transmission=1;vec3 scatter=vec3(0);
 vec3 light=normalize(pc.sunDir.xyz);float cosA=dot(direction,light),phase=.96/(4*3.14159265*pow(1.04-.4*cosA,1.5));
 float time=pc.frameInfo.y*effect.data[0].z;
 for(int i=0;i<count;++i){if(transmission<.01)break;vec3 position=origin+direction*(near+(i+.5)*step),n=abs((position-center)/extents);
  // Reverse-edge smoothstep in the source expressed without undefined GLSL edges.
  vec3 edge=vec3(1)-smoothstep(vec3(1-effect.data[1].x),vec3(1),n);
  float shape=clamp((Fbm(position*effect.data[0].x+vec3(time,time*.7,time*.3))-effect.data[0].w)/max(.0001,1-effect.data[0].w),0,1);
  float density=pc.p[0].w*edge.x*edge.y*edge.z*mix(1,shape,effect.data[0].y);
  if(density<.0001)continue;
  float lightTerm=.5+max(light.y,0)*.3+phase*effect.data[1].z*.7;
  transmission*=exp(-density*effect.data[1].y*step);scatter+=pc.p[0].rgb*density*lightTerm*step*transmission;
 }
 vec3 outputColor=color*transmission+scatter;if(sky&&transmission<.99)outputColor=max(outputColor,pc.p[0].rgb*.35*(1-transmission));
 result=vec4(outputColor,1);
}
