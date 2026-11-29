#version 450
layout(set=0,binding=0) uniform sampler2D image;
layout(location=0) in vec2 texCoord;
layout(location=1) in vec4 tint;
layout(location=2) in float eyeDepth;
layout(location=3) in vec3 worldPosition;
layout(location=4) in vec3 worldNormal;
layout(location=5) flat in vec4 surface;
layout(location=6) flat in vec4 brdf;
layout(set=1,binding=0,std140) uniform Lighting {mat4 shadowVP;vec4 sun;vec4 light;vec4 ambient;vec4 shadow;vec4 sh[9];} lighting;
layout(set=1,binding=1) uniform sampler2D shadowMap;
layout(push_constant) uniform Push { mat4 viewProjection; vec4 fogColor; vec4 fog; vec4 options; } pc;
layout(location=0) out vec4 result;
vec3 linearColor(vec3 x){return mix(x/12.92,pow((x+.055)/1.055,vec3(2.4)),step(vec3(.04045),x));}
float Shadow(vec3 normal){
 if(surface.y<.5||lighting.shadow.x<=0)return 1;
 vec4 projected=lighting.shadowVP*vec4(worldPosition,1);vec3 p=projected.xyz/projected.w;p.xy=p.xy*.5+.5;
 if(any(lessThan(p,vec3(0)))||any(greaterThan(p,vec3(1))))return 1;
 float bias=lighting.shadow.z+lighting.shadow.w*(1-max(0,dot(normal,lighting.sun.xyz))),visibility=0;
 int radius=clamp(int(lighting.sun.w+.5),0,2);float samples=float((2*radius+1)*(2*radius+1));
 for(int y=-radius;y<=radius;++y)for(int x=-radius;x<=radius;++x){float depth=texture(shadowMap,p.xy+vec2(x,y)*lighting.shadow.y).r;visibility+=p.z-bias<=depth?1:0;}
 return mix(1,visibility/samples,lighting.shadow.x);
}
vec3 DirectGGX(vec3 albedo,vec3 n,vec3 l,vec3 v){
 const float pi=3.14159265;float nl=max(0,dot(n,l)),nv=max(.001,dot(n,v));vec3 h=normalize(l+v);
 float nh=max(0,dot(n,h)),vh=max(0,dot(v,h)),metal=clamp(brdf.x,0,1),rough=clamp(1-brdf.y,.08,1),alpha=rough*rough,a2=alpha*alpha;
 float d=a2/(pi*pow(nh*nh*(a2-1)+1,2)),k=(rough+1)*(rough+1)/8;
 float g=(nl/(nl*(1-k)+k))*(nv/(nv*(1-k)+k));vec3 f0=mix(vec3(.04),albedo,metal),f=f0+(1-f0)*pow(1-vh,5);
 // Compatible with the existing diffuse-light units; only explicit materials
 // use the microfacet branch. Shadow visibility is applied by the caller.
 return (albedo*(1-metal)*(1-f)+pi*d*g*f*brdf.z/max(.001,4*nv*nl))*nl;
}
void main(){vec4 sampled=texture(image,texCoord);result=sampled*tint;if(result.a<surface.w)discard;
 vec3 fogColor=pc.fogColor.rgb;if(pc.options.x>0){result.rgb=brdf.w>.5?linearColor(sampled.rgb)*tint.rgb:linearColor(result.rgb);fogColor=linearColor(fogColor);}
 vec3 normal=normalize(worldNormal);float visibility=Shadow(normal);
 if(surface.x>.5){float ndl=max(0,dot(normal,normalize(lighting.sun.xyz)));vec3 ambient=lighting.ambient.rgb;
 if(lighting.ambient.w>.5){float x=normal.x,y=normal.y,z=normal.z;float basis[9]=float[9](.2820947918,.4886025119*y,.4886025119*z,.4886025119*x,1.0925484306*x*y,1.0925484306*y*z,.3153915653*(3*z*z-1),1.0925484306*x*z,.5462742153*(x*x-y*y));ambient=vec3(0);for(int i=0;i<9;++i)ambient+=lighting.sh[i].rgb*basis[i];ambient=max(ambient,vec3(0));}
 if(brdf.w>.5){vec3 albedo=result.rgb;result.rgb=albedo*ambient*(1-clamp(brdf.x,0,1))+lighting.light.rgb*DirectGGX(albedo,normal,normalize(lighting.sun.xyz),normalize(pc.options.yzw-worldPosition))*visibility;}
 else result.rgb*=ambient+lighting.light.rgb*ndl*visibility;}
 else if(surface.y>.5)result.rgb*=mix(.4,1,visibility);
 float transmission=1,z=max(0,eyeDepth);
 if(surface.z>.5){
 if(pc.fog.x>.5&&pc.fog.x<1.5)transmission=1-clamp((z-pc.fog.z)/max(.0001,pc.fog.w-pc.fog.z),0,1);
 else if(pc.fog.x<2.5&&pc.fog.x>1.5)transmission=exp(-pc.fog.y*z);
 else if(pc.fog.x>2.5)transmission=exp(-pc.fog.y*pc.fog.y*z*z);}
 result.rgb=mix(fogColor,result.rgb,transmission);
}
