#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
layout(binding=0) uniform sampler2D source;
layout(binding=1) uniform sampler2D glow;
layout(push_constant) uniform Push {vec4 cameraPos;vec4 sunDir;vec4 lightColor;vec4 frameInfo;vec4 moon;vec4 parameters[3];} pc;
vec3 encode(vec3 c){return mix(1.055*pow(max(c,vec3(0)),vec3(1./2.4))-.055,12.92*c,lessThanEqual(c,vec3(.0031308)));}
void main(){
    float strength=pc.parameters[0].x;
    // Engine down/up kernels preserve each level's DC energy. Four summed
    // levels are normalized before the additive HDR blend, with no threshold.
    vec3 hdr=max(texture(source,uv).rgb,vec3(0))+texture(glow,uv).rgb*(strength*.25);
    // Neutral, hue-preserving highlight shoulder. Keep midtones intact rather
    // than applying the 3D scene's exposure/look to authored pixel art.
    float peak=max(hdr.r,max(hdr.g,hdr.b));
    if(strength>0.&&peak>.95){float mapped=.95+.05*(1.-exp(-(peak-.95)/.05));hdr*=mapped/peak;}
    vec3 display=clamp(hdr,0.,1.);
    color=vec4(pc.parameters[0].y>.5?display:encode(display),1);
}
