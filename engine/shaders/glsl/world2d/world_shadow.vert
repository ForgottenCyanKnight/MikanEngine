#version 450
layout(push_constant) uniform Push {mat4 viewProjection;vec4 fogColor;vec4 fog;vec4 options;} pc;
layout(location=0) in vec3 position;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 color;
layout(location=4) in vec4 material;
layout(location=0) out vec2 texCoord;
layout(location=1) flat out vec2 alpha;
void main(){gl_Position=pc.viewProjection*vec4(position,1);texCoord=uv;alpha=vec2(color.a,material.w);}
