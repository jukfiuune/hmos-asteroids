#version 450
// Full-screen (or push-constant rectangle) quad as a triangle strip of 4 vertices; uv in screen space, so a
// texture of the target's size is sampled 1:1 (as a destination copy is).
layout(push_constant) uniform P { vec4 rect; vec4 k; } p;   // rect: x0 y0 x1 y1 in NDC; k: shader parameters
layout(location = 0) out vec2 uv;
void main() {
    vec2 c = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
    vec2 pos = mix(p.rect.xy, p.rect.zw, c);
    uv = pos * 0.5 + 0.5;
    gl_Position = vec4(pos, 0.0, 1.0);
}
