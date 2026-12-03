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
layout(set=0,binding=0) uniform sampler2D backdrop;
vec3 GlassScene(vec2 uv){return texture(backdrop,clamp(uv,vec2(0),vec2(1))).rgb;}
vec4 ShadeGlass(vec2 pixel, vec4 shape, float radius, vec4 tint, vec2 resolution)
{
    vec2 delta = pixel - shape.xy;
    float c=ui.options.y,s=ui.options.z;
    vec2 p = vec2(c*delta.x+s*delta.y,-s*delta.x+c*delta.y);
    vec2 q = abs(p) - (shape.zw - vec2(radius));
    vec2 corner = max(q, vec2(0.0));
    float distance = length(corner) + min(max(q.x, q.y), 0.0) - radius;
    float shapeCoverage=1.0-smoothstep(-max(fwidth(distance),0.6),0.0,distance);
    if (radius < 3.0 || min(shape.z, shape.w) < 16.0 || tint.a < 0.001 || ui.options.x < 0.5)
        return vec4(tint.rgb,tint.a*shapeCoverage);
    vec2 direction = length(corner) > 0.001 ? normalize(corner) :
        (q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0));
    direction *= vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    direction=vec2(c*direction.x-s*direction.y,s*direction.x+c*direction.y);
    // SDF bevel -> curved lens normal. Artistically exaggerated optical
    // thickness and RGB IORs make dispersion readable at mobile UI sizes.
    float bezel = clamp(min(shape.z,shape.w)*0.42, 12.0, 34.0);
    float edge = 1.0 - smoothstep(0.0, bezel, max(-distance,0.0));
    float slope = edge * 0.98;
    vec3 surfaceNormal = vec3(direction*slope, sqrt(max(1.0-slope*slope,0.001)));
    vec3 incident = vec3(0.0,0.0,-1.0);
    vec3 rayR = refract(incident, surfaceNormal, 1.0/1.42);
    vec3 rayG = refract(incident, surfaceNormal, 1.0/1.52);
    vec3 rayB = refract(incident, surfaceNormal, 1.0/1.66);
    float thickness = clamp(min(shape.z,shape.w)*0.90, 22.0, 56.0);
    vec2 magnify = -delta*0.028*(1.0-edge);
    vec2 bendR = rayR.xy / max(abs(rayR.z),0.25) * thickness;
    vec2 bendG = rayG.xy / max(abs(rayG.z),0.25) * thickness;
    vec2 bendB = rayB.xy / max(abs(rayB.z),0.25) * thickness;
    vec2 uvR = (pixel+magnify+bendR)/resolution;
    vec2 uvG = (pixel+magnify+bendG)/resolution;
    vec2 uvB = (pixel+magnify+bendB)/resolution;
    vec3 spectral = vec3(GlassScene(uvR).r, GlassScene(uvG).g, GlassScene(uvB).b);
    // Clear lip preserves colour fringes; frost is concentrated in the core.
    vec2 spread = vec2(mix(clamp(min(shape.z,shape.w)*0.065,2.0,5.0),0.45,edge))/resolution;
    vec3 frost = (GlassScene(uvG+spread)+GlassScene(uvG-spread)+
        GlassScene(uvG+vec2(spread.x,-spread.y))+GlassScene(uvG+vec2(-spread.x,spread.y)))*0.25;
    vec3 blurred = mix(spectral,frost,0.48*(1.0-edge));
    float lens = edge;
    float saturation = max(tint.r,max(tint.g,tint.b))-min(tint.r,min(tint.g,tint.b));
    vec3 color = mix(blurred, tint.rgb, 0.24 + 0.28*saturation);
    color = mix(color, vec3(0.86,0.92,1.0), 0.035);
    // White specular lip stays legible against both sea and bright sky.
    // Pixel widths use derivative AA, so the fine edge does not shimmer.
    float aa = max(fwidth(distance), 0.6);
    float rim = exp(-abs(distance + 1.15) / max(1.1, aa));
    float light = max(dot(direction, normalize(vec2(-0.55,-0.83))),0.0);
    float counterLight = max(dot(direction, normalize(vec2(0.70,0.71))),0.0);
    float shoulder = exp(-abs(distance + 3.8) / 3.2);
    float innerRim = exp(-abs(distance + bezel*0.25)/2.2);
    float specular = rim * (0.60 + 0.48*light + 0.22*counterLight);
    color = mix(color, vec3(1.0), clamp(specular, 0.0, 0.94));
    color += vec3(0.80,0.89,1.0) * shoulder * (0.06 + 0.16*light);
    color += vec3(0.36,0.48,0.64) * innerRim * counterLight * 0.32;
    color += vec3(0.10,0.13,0.17) * lens * (0.35 + 0.65*light);
    float coverage = 1.0 - smoothstep(-max(fwidth(distance),0.6),0.0,distance);
    return vec4(clamp(color,0.0,1.0), tint.a * coverage);
}
void main(){outColor=ShadeGlass(gl_FragCoord.xy,ui.shape,ui.screen.z,fragColor,ui.screen.xy);}
