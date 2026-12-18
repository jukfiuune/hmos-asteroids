#version 450
// One layer: the texture at the push constant's alpha (k.x), blended src-over by the pipeline.
layout(push_constant) uniform P { vec4 rect; vec4 k; } p;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
void main() { vec4 c = texture(tex, uv); o = vec4(c.rgb, 1.0) * p.k.x; }
