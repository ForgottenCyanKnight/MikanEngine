#version 450

// Solid RGB through the source texture's alpha. RGB stays zero for fully
// transparent texels, including when using premultiplied ONE blending.
layout(binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 fragUV;
layout(location = 1) in vec4 fragColor;
layout(location = 0) out vec4 outColor;

void main() {
    float alpha = texture(tex, fragUV).a * fragColor.a;
    outColor = vec4(alpha > 0.0 ? fragColor.rgb : vec3(0.0), alpha);
}
