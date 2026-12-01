#version 450
layout(location=0) in vec4 position;
layout(location=1) in vec2 texcoord;
layout(location=2) in vec3 lightColor;
layout(location=3) in vec3 footOffset;
layout(location=0) out vec2 uv;
layout(location=1) out vec3 tint;
layout(location=2) out vec3 flags;
void main() {
    gl_Position = position;
    uv = texcoord;
    tint = lightColor;
    flags = footOffset;
}
