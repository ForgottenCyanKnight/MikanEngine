#version 450
layout(set=0,binding=0) uniform sampler2D image;
layout(location=0) in vec2 texCoord;
layout(location=1) flat in vec2 alpha;
void main(){if(texture(image,texCoord).a*alpha.x<alpha.y)discard;}
