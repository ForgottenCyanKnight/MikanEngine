layout(push_constant) uniform Push {
 vec4 cameraPos;vec4 sunDir;vec4 lightColor;vec4 frameInfo;vec4 moonLightColor;vec4 p[3];
} pc;
layout(binding=8,std140) uniform Camera {
 vec4 cameraPos;mat4 proj;mat4 view;mat4 prevViewProj;mat4 invProj;mat4 invView;
} camera;
vec3 DecodeSRGB(vec3 x){return mix(x/12.92,pow((x+.055)/1.055,vec3(2.4)),step(vec3(.04045),x));}
vec3 EncodeSRGB(vec3 x){x=max(x,vec3(0));return mix(x*12.92,1.055*pow(x,vec3(1./2.4))-.055,step(vec3(.0031308),x));}
float ViewDepth(float depth){return camera.proj[3][2]/(depth-camera.proj[2][2]);}
vec2 SunUV(){vec4 clip=camera.proj*camera.view*vec4(camera.cameraPos.xyz+normalize(pc.sunDir.xyz)*1000,1);return clip.xy/clip.w*.5+.5;}
