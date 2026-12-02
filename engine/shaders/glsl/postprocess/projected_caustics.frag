#version 450
// Texture-driven animated caustics on opaque geometry, composed in HDR before fog.
// Uses authored clip-projection scale/speed and only upward-facing underwater surfaces.
layout(location=0) in vec2 fragTexCoord;
layout(location=0) out vec4 outColor;
layout(binding=0) uniform sampler2D sceneColor;
layout(binding=1) uniform sampler2D sceneDepth;
layout(binding=2) uniform sampler2D sceneNormal;
layout(binding=3) uniform sampler2D causticTexture;
layout(binding=8) uniform Camera {vec4 cameraPos;mat4 proj;mat4 view;mat4 prevViewProj;mat4 invProj;mat4 invView;} cam;
layout(push_constant) uniform PC {vec4 cameraPos;vec4 sunDir;vec4 lightColor;vec4 frameInfo;vec4 moonLightColor;vec4 parameters[3];} pc;
vec3 normalDecode(vec2 p){vec3 n=vec3(p,1-abs(p.x)-abs(p.y));if(n.z<0)n.xy=(1-abs(n.yx))*mix(vec2(-1),vec2(1),greaterThanEqual(n.xy,vec2(0)));return normalize(n);}
void main(){
 vec4 base=texture(sceneColor,fragTexCoord);float depth=texture(sceneDepth,fragTexCoord).r;
 if(depth>=.999999){outColor=base;return;}
 vec4 v=cam.invProj*vec4(fragTexCoord*2-1,depth,1);v/=v.w;vec3 w=(cam.invView*v).xyz;
 vec4 cfg=pc.parameters[0];if(w.y>=cfg.x){outColor=base;return;}
 vec4 clip=cam.proj*v;float t=pc.parameters[2].x;
 vec2 uv=clip.xy*cfg.yz+vec2(t/20,t)*cfg.w;
 vec3 n=normalDecode(texture(sceneNormal,fragTexCoord).xy);
 float fade=max(0,1-(cfg.x-w.y)/max(pc.parameters[2].y,.01));
 vec3 light=texture(causticTexture,uv).rgb*pc.parameters[1].rgb;
 outColor=vec4(base.rgb+light*max(n.y,0)*fade*pc.parameters[1].a,base.a);
}
