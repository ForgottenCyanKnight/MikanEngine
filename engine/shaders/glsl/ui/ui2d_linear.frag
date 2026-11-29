#version 450
// Linear-light variant for explicitly requested FP16 sprite targets only.
layout(constant_id=0) const int mode=0;
layout(binding=0) uniform sampler2D tex;
layout(location=0) in vec2 fragUV;
layout(location=1) in vec4 fragColor;
layout(location=2) in float fragScreenPxRange;
layout(location=0) out vec4 outColor;
vec3 decode(vec3 c){c=max(c,vec3(0));return mix(pow((c+.055)/1.055,vec3(2.4)),c/12.92,lessThanEqual(c,vec3(.04045)));}
void main(){
    vec4 sampleColor=texture(tex,fragUV);
    float alpha=sampleColor.a*fragColor.a;
    // Preserve authored pixel-art tinting, then perform alpha/additive
    // compositing in linear light on the floating-point attachment.
    vec3 rgb=decode(sampleColor.rgb*fragColor.rgb);
    if(mode==1||mode==3){
        vec3 d=sampleColor.rgb;float sd=max(min(d.r,d.g),min(max(d.r,d.g),d.b));
        float preciseAlpha=clamp(max(fragScreenPxRange,1.)*(sd-.5)+.5,0.,1.);
        float fallback=smoothstep(.5-fwidth(sd),.5+fwidth(sd),sd);
        alpha=fragColor.a*mix(fallback,preciseAlpha,smoothstep(.5,1.5,fragScreenPxRange));
        rgb=decode(fragColor.rgb);
    }else if(mode==4||mode==5||mode==7){
        rgb=alpha>0.?decode(fragColor.rgb):vec3(0);
    }
    // Preserve the source mask/premultiplied material's ONE blend semantics.
    // FP16 retains additive values above one instead of saturating per sprite.
    outColor=vec4(rgb,alpha);
}
