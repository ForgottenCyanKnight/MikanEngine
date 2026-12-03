#version 450
// Liquid-glass optics adapted from MikanEngine-ohos scene_overlay.frag and
// scene_text.frag. Sample the already resolved current-view LDR backdrop:
// the original GLES path does the same; a second AgX would double-tonemap.
layout(push_constant) uniform GlassUI {
    layout(offset=64) vec4 shape;
    vec4 screen;
    vec4 options;
} ui;
layout(location=1) in vec4 fragColor;
layout(location=0) out vec4 outColor;
layout(location=0) in vec2 fragUV;
layout(location=2) in float fragScreenPxRange;
layout(set=0,binding=0) uniform sampler2D textAtlas;
layout(set=1,binding=0) uniform sampler2D backdrop;
vec3 TitleScene(vec2 uv){return texture(backdrop,clamp(uv,vec2(0),vec2(1))).rgb;}
vec3 GlassTitle(vec2 pixel, vec2 gradient, float insidePx, vec2 resolution)
{
    vec2 direction = gradient / max(length(gradient),0.00001);
    float bevel = 1.0 - smoothstep(0.0,3.2,max(insidePx,0.0));
    float slope = bevel*0.94;
    vec3 normal = vec3(-direction*slope,sqrt(max(1.0-slope*slope,0.001)));
    vec3 rayR = refract(vec3(0.0,0.0,-1.0),normal,1.0/1.42);
    vec3 rayG = refract(vec3(0.0,0.0,-1.0),normal,1.0/1.52);
    vec3 rayB = refract(vec3(0.0,0.0,-1.0),normal,1.0/1.66);
    vec2 offsetR = rayR.xy/max(abs(rayR.z),0.25)*11.0;
    vec2 offsetG = rayG.xy/max(abs(rayG.z),0.25)*11.0;
    vec2 offsetB = rayB.xy/max(abs(rayB.z),0.25)*11.0;
    vec3 through = vec3(TitleScene((pixel+offsetR)/resolution).r,
        TitleScene((pixel+offsetG)/resolution).g,TitleScene((pixel+offsetB)/resolution).b);
    float rim = exp(-abs(insidePx)/1.15);
    float highlight = 0.25 + 0.75*max(dot(-direction,normalize(vec2(-0.55,-0.83))),0.0);
    vec3 color = mix(through,vec3(0.78,0.87,0.98),0.38);
    color += vec3(0.65,0.76,0.90)*rim*highlight*0.70;
    return clamp(color,0.0,1.0);
}
float median(float r, float g, float b)
{
    return max(min(r, g), min(max(r, g), b));
}

void main()
{
    vec4 sample4 = texture(textAtlas, fragUV);
    float sd = median(sample4.r, sample4.g, sample4.b);
    float effectiveRange = max(abs(fragScreenPxRange), 1.0);
    float preciseAlpha = clamp(effectiveRange * (sd - 0.5) + 0.5, 0.0, 1.0);
    float width = fwidth(sd);
    float fallback = smoothstep(0.5 - width, 0.5 + width, sd);
    float blend = smoothstep(0.5, 1.5, abs(fragScreenPxRange));
    float alpha = mix(fallback, preciseAlpha, blend);
    vec3 color = fragColor.rgb;
    if (fragScreenPxRange < 0.0) color = GlassTitle(gl_FragCoord.xy,vec2(dFdx(sd),dFdy(sd)),
        abs(fragScreenPxRange)*(sd-0.5),ui.screen.xy);
    outColor = vec4(color, fragColor.a * alpha);
}
