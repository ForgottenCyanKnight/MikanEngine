#version 450
#extension GL_GOOGLE_include_directive : require
#include "../water/water_wave.glsl"
// WaterComponent geometry supplies coverage and surface distance. This small
// compositor is suitable for mobile side-view scenes; opaque depth keeps land
// and creatures in front of the water from being painted over.
layout(location=0) in vec2 fragTexCoord;
layout(location=0) out vec4 outColor;
layout(binding=0) uniform sampler2D sceneColor;
layout(binding=1) uniform sampler2D sceneDepth;
layout(binding=2) uniform sampler2D waterTarget;
layout(binding=3) uniform samplerCube skyCube;
layout(binding=8) uniform Camera {vec4 cameraPos;mat4 proj;mat4 view;mat4 prevViewProj;mat4 invProj;mat4 invView;} cam;
layout(push_constant) uniform PC {vec4 cameraPos;vec4 sunDir;vec4 lightColor;vec4 frameInfo;vec4 moonLightColor;vec4 parameters[3];} pc;
vec3 viewPos(float d){vec4 p=cam.invProj*vec4(fragTexCoord*2-1,d,1);return p.xyz/p.w;}
void main(){
 vec3 base=texture(sceneColor,fragTexCoord).rgb;vec4 water=texture(waterTarget,fragTexCoord);
 float d=texture(sceneDepth,fragTexCoord).r;float opaqueDistance=d<.999999?length(viewPos(d)):1e8;
 if(water.r<.5||water.g>=opaqueDistance-.015){outColor=vec4(base,1);return;}
 vec3 ray=normalize(mat3(cam.invView)*normalize(viewPos(.5)));
 vec3 world=cam.cameraPos.xyz+ray*water.g;float time=pc.parameters[0].x;
 vec3 N=WaterWaveNormal(world.xz,time);if(dot(N,-ray)<0)N=-N;
 float fresnel=.025+.975*pow(1-clamp(dot(-ray,N),0,1),5);
 vec2 offset=N.xz*.006;vec2 uv=clamp(fragTexCoord+offset,vec2(.001),vec2(.999));
 vec4 displaced=texture(waterTarget,uv);float dd=texture(sceneDepth,uv).r;
 vec4 vv=cam.invProj*vec4(uv*2-1,dd,1);float displacedDistance=length(vv.xyz/vv.w);
 vec3 refracted=base;if(dd>=.999999||displacedDistance>water.g)refracted=texture(sceneColor,uv).rgb;
 vec3 reflected=texture(skyCube,reflect(ray,N)).rgb;
 vec3 tint=pc.parameters[1].rgb;
 vec3 color=mix(refracted,tint,.12);color=mix(color,reflected,clamp(fresnel*.65,0,.75));
 float shore=1-smoothstep(.03,.4,opaqueDistance-water.g);
 float ripple=pow(max(0,sin(world.x*1.7+world.z*.7+time*2)),12);
 color+=vec3(.12,.24,.25)*(shore*.55+ripple*.14);
 // Underwater rays to a distant surface travel through the same water as
 // opaque geometry. Fade the reflection into the already fogged scene.
 if(cam.cameraPos.y<pc.parameters[0].z)color=mix(base,color,exp(-max(pc.parameters[0].y,0)*water.g));
 outColor=vec4(color,1);
}
