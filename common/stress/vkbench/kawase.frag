#version 450
// One Kawase pass: four bilinear taps at +-(offset + 0.5) texels (k.xy = texel size, k.z = offset).
layout(push_constant) uniform P { vec4 rect; vec4 k; } p;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
void main() {
    vec2 d = p.k.xy * (p.k.z + 0.5);
    o = 0.25 * (texture(tex, uv + vec2(d.x, d.y)) + texture(tex, uv + vec2(-d.x, d.y)) +
                texture(tex, uv + vec2(d.x, -d.y)) + texture(tex, uv + vec2(-d.x, -d.y)));
}
