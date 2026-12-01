#version 450
layout(set=0,binding=0) uniform sampler2D material;
layout(location=0) in vec2 uv;
layout(location=1) in vec3 tint;
layout(location=2) in vec3 flags;
layout(location=0) out vec4 color;
void main() {
    vec4 base = texture(material, uv);
    float a = base.a * flags.x;
    if (a <= flags.y) discard;
    color = vec4(base.rgb * tint, a);
}
