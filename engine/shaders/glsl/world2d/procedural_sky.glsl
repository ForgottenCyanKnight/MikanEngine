// Adapted to GLSL from Unity's Skybox/Procedural, MIT licensed.
// Copyright (c) 2016 Unity Technologies.
// See engine/licenses/Unity-Builtin-Shaders-MIT.txt.
float AtmosphereScale(float cosine){float x=1-cosine;return .25*exp(-.00287+x*(.459+x*(3.83+x*(-6.80+x*5.25))));}
void SkyVertex(vec3 eyeRay,vec3 lightDir,out vec3 sky,out vec3 ground,out vec3 sun){
 const float pi=3.14159265,outer=1.025,cameraHeight=.0001,scale=40,scaleOverDepth=160;
 float rayleigh=.0025*pow(pc.p[1].y,2.5),krSun=rayleigh*20,kr4Pi=rayleigh*4*pi;
 const float kmSun=.02,km4Pi=.001*4*pi;
 vec3 wavelength=mix(vec3(.5,.42,.325),vec3(.8,.72,.625),vec3(1)-pc.p[0].rgb);
 vec3 invWavelength=1/pow(wavelength,vec3(4));
 vec3 cameraPosition=vec3(0,1+cameraHeight,0),cIn,cOut;
 if(eyeRay.y>=0){
  float distance=sqrt(outer*outer+eyeRay.y*eyeRay.y-1)-eyeRay.y;
  float initialDepth=exp(scaleOverDepth*(-cameraHeight));
  float startOffset=initialDepth*AtmosphereScale(dot(eyeRay,cameraPosition)/(1+cameraHeight));
  float sampleLength=distance/2,scaledLength=sampleLength*scale;vec3 sampleRay=eyeRay*sampleLength,point=cameraPosition+sampleRay*.5,front=vec3(0);
  for(int i=0;i<2;++i){float height=length(point),depth=exp(scaleOverDepth*(1-height));float scatter=startOffset+depth*(AtmosphereScale(dot(lightDir,point)/height)-AtmosphereScale(dot(eyeRay,point)/height));vec3 attenuation=exp(-clamp(scatter,0,50)*(invWavelength*kr4Pi+km4Pi));front+=attenuation*(depth*scaledLength);point+=sampleRay;}
  cIn=front*(invWavelength*krSun);cOut=front*kmSun;
 }else{
  float distance=-cameraHeight/min(-.001,eyeRay.y);vec3 position=cameraPosition+distance*eyeRay;
  float depth=exp(-cameraHeight*4),cameraScale=AtmosphereScale(dot(-eyeRay,position));float offset=depth*cameraScale,total=AtmosphereScale(dot(lightDir,position))+cameraScale;
  float sampleLength=distance/2;vec3 point=cameraPosition+eyeRay*sampleLength*.5;float height=length(point);depth=exp(scaleOverDepth*(1-height));float scatter=depth*total-offset;
  vec3 attenuation=exp(-clamp(scatter,0,50)*(invWavelength*kr4Pi+km4Pi));vec3 front=attenuation*(depth*sampleLength*scale);
  cIn=front*(invWavelength*krSun+kmSun);cOut=clamp(attenuation,0,1);
 }
 float eyeCos=dot(lightDir,-eyeRay);sky=pc.p[1].x*cIn*(.75+.75*eyeCos*eyeCos);
 ground=pc.p[1].x*(cIn+DecodeSRGB(pc.p[2].rgb)*cOut);
 sun=15*clamp(cOut,0,1)*pc.lightColor.rgb/clamp(length(pc.lightColor.rgb),.25,1);
 sun*=mix(vec3(1),vec3(1,.9,.7),clamp(pc.p[1].w,0,1));
}
// Evaluate the original scattering equations continuously. Unity's internal
// skybox tessellation is not present in the archive; vertex interpolation remains
// a documented difference, with solar energy calibration kept in project data.
vec3 ProceduralSky(vec3 eyeRay,vec3 lightDir){
 vec3 sky,ground,sun;SkyVertex(eyeRay,lightDir,sky,ground,sun);
 vec3 color=mix(sky,ground,clamp(-eyeRay.y/.02,0,1));
 if(eyeRay.y>0){float focused=pow(clamp(dot(lightDir,eyeRay),0,1),pc.p[1].z);
 float denominator=max(pow(1+.9801-1.98*focused,pow(pc.p[0].w,.65)*10),.0001);
 float phase=1.5*((1-.9801)/(2+.9801))*(1+focused*focused)/denominator;
 color+=sun*phase*pc.p[2].w;}
 return max(color,vec3(0));
}
