#version 450
// Generic HDR distance fog with an authored height/color ramp. No game assets
// or game-specific constants; parameters are supplied by the postprocess JSON.
layout(location=0) in vec2 fragTexCoord;
layout(location=0) out vec4 outColor;
layout(binding=0) uniform sampler2D sceneColor;
layout(binding=1) uniform sampler2D sceneDepth;
layout(binding=8) uniform Camera {
 vec4 cameraPos;mat4 proj;mat4 view;mat4 prevViewProj;mat4 invProj;mat4 invView;
} cam;
layout(binding=9) uniform Effect {vec4 values[8];} effect;
layout(push_constant) uniform PC {
 vec4 cameraPos;vec4 sunDir;vec4 lightColor;vec4 frameInfo;vec4 moonLightColor;vec4 parameters[3];
} pc;
vec4 parameter(int index){if(index<3)return pc.parameters[index];return effect.values[index-3];}
vec3 linearColor(vec3 c){return mix(c/12.92,pow((max(c,vec3(0))+.055)/1.055,vec3(2.4)),greaterThan(c,vec3(.04045)));}
vec3 ramp(float y,int count){
 vec4 a=parameter(1);if(y<=a.w)return linearColor(a.rgb);
 for(int i=2;i<=count;i++){vec4 b=parameter(i);if(y<=b.w)return linearColor(mix(a.rgb,b.rgb,clamp((y-a.w)/max(b.w-a.w,.0001),0,1)));a=b;}
 return linearColor(a.rgb);
}
void main(){
 vec4 cfg=parameter(0);int count=clamp(int(cfg.z+.5),1,9);
 vec4 source=texture(sceneColor,fragTexCoord);float depth=texture(sceneDepth,fragTexCoord).r;
 if(cfg.x<=0){outColor=source;return;}
 vec4 view=cam.invProj*vec4(fragTexCoord*2-1,depth,1);view/=abs(view.w)>.000001?view.w:.000001;
 vec3 world=(cam.invView*vec4(view.xyz,1)).xyz;
 bool submerged=cam.cameraPos.y<cfg.y;
 vec3 fog=ramp(min(cam.cameraPos.y,cfg.y),count);
 if(depth>=.999999){outColor=vec4(submerged?fog:source.rgb,source.a);return;}
 float distanceInWater=length(view.xyz);
 if(!submerged){
  if(world.y>=cfg.y){outColor=source;return;}
  distanceInWater*=clamp((cfg.y-world.y)/max(cam.cameraPos.y-world.y,.0001),0,1);
 }else if(world.y>cfg.y)distanceInWater*=clamp((cfg.y-cam.cameraPos.y)/max(world.y-cam.cameraPos.y,.0001),0,1);
 float transmission=exp(-max(cfg.x,0)*distanceInWater);
 outColor=vec4(mix(fog,source.rgb,transmission),source.a);
}
