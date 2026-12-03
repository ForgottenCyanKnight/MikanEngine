#version 450
// Deferred adaptation of original scene_model.frag. Geometry/material import,
// actual native cascade shadow maps, and all model visual effects stay native.
layout(location=0) in vec2 fragTexCoord;
layout(location=0) out vec4 outColor;
layout(binding=0) uniform sampler2D nativeComposite;
layout(binding=1) uniform sampler2D sceneDepth;
layout(binding=2) uniform sampler2D albedoTexture;
layout(binding=3) uniform sampler2D normalTexture;
layout(binding=4) uniform sampler2D materialTexture;
layout(binding=5) uniform samplerCube prefilteredTexture;
layout(binding=6) uniform samplerCube irradianceTexture;
layout(binding=7) uniform sampler2D brdfLutTexture;
layout(binding=8) uniform sampler2DArrayShadow csmShadowMaps;
layout(binding=9) uniform sampler2D emissionTexture;
layout(binding=10) uniform samplerCube sourceSkybox;
layout(binding=11) uniform CameraUBO {
 vec4 cameraPos;mat4 proj;mat4 view;mat4 prevViewProj;mat4 invProj;mat4 invView;
 mat4 csmMatrices[4];vec4 csmSplitFars;vec4 csmParams;
} cam;
layout(push_constant) uniform ProjectPush {
 vec4 cameraPos;vec4 sunDir;vec4 lightColor;vec4 frameInfo;vec4 moonLight;
 vec4 parameters[3];
} pc;
const float PI=3.14159265359;
vec2 SignNotZero(vec2 v){return vec2(v.x<0.?-1.:1.,v.y<0.?-1.:1.);}
vec3 OctahedronDecode(vec2 v){vec3 n=vec3(v,1.-abs(v.x)-abs(v.y));if(n.z<0.)n.xy=(1.-abs(n.yx))*SignNotZero(n.xy);return normalize(n);}
float CascadeSample(int level,vec3 world,float NoL){
 vec4 clip=cam.csmMatrices[level]*vec4(world,1.);if(abs(clip.w)<1.e-6)return 1.;
 vec3 ndc=clip.xyz/clip.w;vec2 uv=ndc.xy*.5+.5;
 if(any(lessThan(uv,vec2(0)))||any(greaterThan(uv,vec2(1)))||ndc.z<=0.||ndc.z>=1.)return 1.;
 float bias=mix(.002,.0001,NoL);vec2 texel=1./vec2(textureSize(csmShadowMaps,0).xy);float visible=0.;
 // Real engine cascades, with the reference material's 3x3 PCF footprint.
 for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++)visible+=texture(csmShadowMaps,vec4(uv+vec2(x,y)*texel,float(level),ndc.z-bias));
 return visible/9.;
}
float ShadowVisibility(vec3 world,vec3 N,vec3 L){
 if(dot(N,L)<=0.)return 0.;if(cam.csmParams.y<.5)return 1.;
 int count=clamp(int(cam.csmParams.x+.5),0,4),selected=-1;
 float depth=-(cam.view*vec4(world,1.)).z;
 if(depth<=0.)return 1.;for(int i=0;i<count;i++)if(depth<=cam.csmSplitFars[i]){selected=i;break;}
 if(selected<0)return 1.;float lit=CascadeSample(selected,world+N*.01,max(dot(N,L),0.));
 float previous=selected>0?cam.csmSplitFars[selected-1]:0.;
 float width=max((cam.csmSplitFars[selected]-previous)*.15,.05);
 float weight=smoothstep(cam.csmSplitFars[selected]-width,cam.csmSplitFars[selected],depth);
 if(selected==count-1)return mix(lit,1.,weight);
 return mix(lit,CascadeSample(selected+1,world+N*.01,max(dot(N,L),0.)),weight);
}
float D_GGX(float NoH, float perceptualRoughness)
{
    float alpha = perceptualRoughness * perceptualRoughness;
    float alphaSq = alpha * alpha;
    float f = NoH * NoH * (alphaSq - 1.0) + 1.0;
    return alphaSq / (PI * f * f);
}

float V_SmithGGXCorrelated(float NoV, float NoL, float perceptualRoughness)
{
    float alpha = perceptualRoughness * perceptualRoughness;
    float alphaSq = alpha * alpha;
    float ggxV = NoL * sqrt(NoV * NoV * (1.0 - alphaSq) + alphaSq);
    float ggxL = NoV * sqrt(NoL * NoL * (1.0 - alphaSq) + alphaSq);
    return 0.5 / max(ggxV + ggxL, 1e-4);
}

vec3 F_Schlick(vec3 f0, float VoH)
{
    float f = pow(1.0 - VoH, 5.0);
    return f0 + (1.0 - f0) * f;
}

vec3 EnvBRDF(vec3 f0, float roughness, float NoV)
{
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    vec3 fssEss = f0 * ab.x + ab.y;
    float ems = 1.0 - (ab.x + ab.y);
    vec3 fAvg = f0 + (1.0 - f0) / 21.0;
    vec3 fmsEms = ems * fssEss * fAvg / max(1.0 - fAvg * ems, 1e-4);
    return fssEss + fmsEms;
}

float SpecOcclusion(float NoV, float ao, float roughness)
{
    return clamp(pow(NoV + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao, 0.0, 1.0);
}

vec3 PointLight(vec3 lightPos, vec3 lightColor, vec3 N, vec3 V, float NoV,
    vec3 albedo, float metallic, float roughness, vec3 F0, vec3 worldPos)
{
    vec3 toLight = lightPos - worldPos;
    float distanceToLight = length(toLight);
    // Distance cutoff (lockstep with the GLES lighting shader): with the
    // scene's intensity scale (color * 8) the falloff at 30 m is under 1%.
    if (distanceToLight > 30.0) {
        return vec3(0.0);
    }
    vec3 L = toLight / max(distanceToLight, 1e-4);
    float attenuation = 1.0 / (1.0 + distanceToLight * distanceToLight);
    vec3 H = normalize(V + L);
    float NoL = max(dot(N, L), 0.0);
    float NoH = max(dot(N, H), 0.0);
    float VoH = max(dot(V, H), 0.0);
    vec3 F = F_Schlick(F0, VoH);
    vec3 specular = D_GGX(NoH, roughness) * V_SmithGGXCorrelated(NoV,
        max(NoL, 1e-4), roughness) * F;
    vec3 diffuse = (1.0 - F) * (1.0 - metallic) * albedo / PI;
    return (diffuse + specular) * lightColor * NoL * attenuation;
}


void main(){
 float depth=texture(sceneDepth,fragTexCoord).r;
 // Original source screens render either clear, sky only, or the full world.
 // Read the selected source cube directly: native physical-sky composite is
 // not a substitute for the reference's rawfile skybox.
 float sceneMode=pc.parameters[1].w;
 if(sceneMode<.5){outColor=vec4(.02,.04,.08,1);return;}
 if(sceneMode<1.5||depth>=.999999){
  vec3 ray=normalize(mat3(cam.invView)*(cam.invProj*vec4(fragTexCoord*2.-1.,1,1)).xyz);
  outColor=vec4(textureLod(sourceSkybox,ray,0.).rgb,1);return;
 }
 vec4 encoded=texture(albedoTexture,fragTexCoord);vec3 albedo=pow(max(encoded.rgb,vec3(0)),vec3(2.2));
 if(abs(encoded.a-.25)<.01){outColor=vec4(albedo,1);return;}
 vec4 h=cam.invView*cam.invProj*vec4(fragTexCoord*2.-1.,depth,1.);vec3 world=h.xyz/h.w;
 vec3 N=OctahedronDecode(texture(normalTexture,fragTexCoord).xy);
 vec4 material=texture(materialTexture,fragTexCoord);float metallic=clamp(material.r,0.,1.);
 float roughness=clamp(material.g,.045,1.),ao=clamp(material.b,0.,1.);
 vec3 V=normalize(cam.cameraPos.xyz-world);float NoV=max(dot(N,V),1.e-4);vec3 F0=mix(vec3(.04),albedo,metallic);
 vec3 L=normalize(pc.sunDir.xyz);vec3 H=normalize(V+L);float NoL=max(dot(N,L),0.);
 vec3 F=F_Schlick(F0,max(dot(V,H),0.));
 vec3 direct=((1.-F)*(1.-metallic)*albedo/PI+D_GGX(max(dot(N,H),0.),roughness)*V_SmithGGXCorrelated(NoV,max(NoL,1.e-4),roughness)*F)*pc.lightColor.rgb*NoL*ShadowVisibility(world,N,L);
 vec3 pointLights=vec3(0);
 if(pc.parameters[0].x>.5)pointLights=
  PointLight(vec3(12.,-.64,-12.),vec3(1.,.12,.10)*8.,N,V,NoV,albedo,metallic,roughness,F0,world)+
  PointLight(vec3(0.,-.64,0.),vec3(.10,.25,1.)*8.,N,V,NoV,albedo,metallic,roughness,F0,world)+
  PointLight(vec3(6.,-.64,-6.),vec3(.10,1.,.18)*8.,N,V,NoV,albedo,metallic,roughness,F0,world);
 vec3 irradiance=texture(irradianceTexture,N).rgb;
 vec3 Fibl=F_Schlick(F0,NoV);vec3 diffuseIbl=irradiance*albedo*(1.-Fibl)*(1.-metallic);
 vec3 prefiltered=textureLod(prefilteredTexture,reflect(-V,N),roughness*float(max(textureQueryLevels(prefilteredTexture)-1,0))).rgb;
 // The native PNG loader flips rows; the source rawfile uploader did not.
 vec2 splitSum=textureLod(brdfLutTexture,vec2(NoV,1.-roughness),0.).rg;
 vec3 fssEss=F0*splitSum.x+vec3(splitSum.y);float ems=clamp(1.-(splitSum.x+splitSum.y),0.,1.);
 vec3 fAvg=F0+(1.-F0)/21.;vec3 fmsEms=ems*fssEss*fAvg/max(1.-fAvg*ems,1.e-4);
 vec3 specularIbl=prefiltered*SpecOcclusion(NoV,ao,roughness)*(fssEss+fmsEms);
 // Opt-in RGB emission MRT preserves the authored texture and HDR factor;
 // gain 3 is the original source material shader's explicit emission gain.
 vec4 authoredEmission=texture(emissionTexture,fragTexCoord);
 vec3 emission=authoredEmission.rgb*authoredEmission.a*3.;
 vec3 color=direct+pointLights+diffuseIbl*ao+specularIbl+emission;
 if(encoded.a>.001&&encoded.a<.21){float edge=clamp((encoded.a*255.-1.)/50.,0.,1.);color+=vec3(1.6,.55,.12)*2.*edge;}
 outColor=vec4(max(color,vec3(0)),1);
}
