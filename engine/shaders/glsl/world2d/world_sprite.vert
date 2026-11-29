#version 450
layout(push_constant) uniform Push { mat4 viewProjection; vec4 fogColor; vec4 fog; vec4 options; } pc;
layout(location=0) in vec3 position;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 color;
layout(location=3) in vec3 normal;
layout(location=4) in vec4 material;
layout(location=5) in vec4 shading;
layout(location=0) out vec2 texCoord;
layout(location=1) out vec4 tint;
layout(location=2) out float eyeDepth;
layout(location=3) out vec3 worldPosition;
layout(location=4) out vec3 worldNormal;
layout(location=5) flat out vec4 surface;
layout(location=6) flat out vec4 brdf;
void main(){gl_Position=pc.viewProjection*vec4(position,1);texCoord=uv;tint=color;eyeDepth=gl_Position.w;worldPosition=position;worldNormal=normal;surface=material;brdf=shading;}
