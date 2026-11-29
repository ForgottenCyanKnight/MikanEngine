#version 450
layout(binding=0) uniform sampler2D image;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 result;
void main(){vec2 p=1./vec2(textureSize(image,0));result=(texture(image,uv)+texture(image,uv+vec2(p.x,0))+texture(image,uv-vec2(p.x,0))+texture(image,uv+vec2(0,p.y))+texture(image,uv-vec2(0,p.y)))*.2;}
