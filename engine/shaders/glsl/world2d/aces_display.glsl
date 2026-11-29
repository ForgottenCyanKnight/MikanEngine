// ACES AP0/AP1 reference transforms: Copyright 2015 A.M.P.A.S.
// Display curve fit: Stephen Hill / Baking Lab, MIT (Copyright 2016 MJP).
// Notices: engine/licenses/ACES-Academy.txt and BakingLab-MIT.txt.
vec3 ColorMatrix(vec3 x,vec3 r,vec3 g,vec3 b){return vec3(dot(r,x),dot(g,x),dot(b,x));}
vec3 AcesAP0(vec3 x){return ColorMatrix(x,vec3(.4397010,.3829780,.1773350),vec3(.0897923,.8134230,.0967616),vec3(.0175440,.1115440,.8707040));}
vec3 AcesAP1(vec3 x){return ColorMatrix(x,vec3(1.4514393161,-.2365107469,-.2149285693),vec3(-.0765537734,1.1762296998,-.0996759264),vec3(.0083161484,-.0060324498,.9977163014));}
vec3 AP1ToXYZ(vec3 x){return ColorMatrix(x,vec3(.6624541811,.1340042065,.1561876870),vec3(.2722287168,.6740817658,.0536895174),vec3(-.0055746495,.0040607335,1.0103391003));}
vec3 XYZToAP1(vec3 x){return ColorMatrix(x,vec3(1.6410233797,-.3248032942,-.2364246952),vec3(-.6636628587,1.6153315917,.0167563477),vec3(.0117218943,-.0082844420,.9883948585));}
vec3 DimSurround(vec3 x){
 vec3 xyz=AP1ToXYZ(x);float sum=max(dot(xyz,vec3(1)),.0001);vec2 chroma=xyz.xy/sum;
 float y=pow(clamp(xyz.y,0,65504),.9811),scale=y/max(chroma.y,.0001);
 return XYZToAP1(vec3(chroma.x*scale,y,(1-chroma.x-chroma.y)*scale));
}
vec3 AcesDisplay(vec3 linearRGB){
 vec3 ap0=AcesAP0(max(linearRGB,vec3(0)));
 float smallest=min(ap0.r,min(ap0.g,ap0.b)),largest=max(ap0.r,max(ap0.g,ap0.b));
 float saturation=(max(largest,.0001)-max(smallest,.0001))/max(largest,.01);
 float chroma=sqrt(max(0,ap0.b*(ap0.b-ap0.g)+ap0.g*(ap0.g-ap0.r)+ap0.r*(ap0.r-ap0.b)));
 float yc=(dot(ap0,vec3(1))+1.75*chroma)/3;
 float shaped=(saturation-.4)/.2,t=max(1-abs(shaped)*.5,0);
 float gain=.05*(1+sign(shaped)*(1-t*t))*.5;
 float glow=yc<=.08*(2./3.)?gain:yc>=.16?0:gain*(.08/yc-.5);
 ap0*=1+glow;
 float hue=0;if(ap0.r!=ap0.g||ap0.g!=ap0.b)hue=degrees(atan(sqrt(3.)*(ap0.g-ap0.b),2*ap0.r-ap0.g-ap0.b));
 float weight=smoothstep(0,1,1-abs(2*hue/135.));weight*=weight;
 ap0.r+=weight*saturation*(.03-ap0.r)*.18;
 const vec3 luminance=vec3(.272229,.674082,.0536895);
 vec3 ap1=max(AcesAP1(ap0),vec3(0));ap1=mix(vec3(dot(ap1,luminance)),ap1,.96);
 vec3 display=(ap1*(ap1+.0245786)-.000090537)/(ap1*(.983729*ap1+.4329510)+.238081);
 display=DimSurround(display);display=mix(vec3(dot(display,luminance)),display,.93);
 vec3 xyz=AP1ToXYZ(display);
 xyz=ColorMatrix(xyz,vec3(.98722400,-.00611327,.0159533),vec3(-.00759836,1.00186000,.0053302),vec3(.00307257,-.00509595,1.0816800));
 return clamp(ColorMatrix(xyz,vec3(3.2409699419,-1.5373831776,-.4986107603),vec3(-.9692436363,1.8759675015,.0415550574),vec3(.0556300797,-.2039769589,1.0569715142)),0,1);
}
