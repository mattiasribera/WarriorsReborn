#version 450
// The 3D skyline (--skyline-3d, renderer_skyline3d): the city mesh (src/skyline3d.h, design metres)
// placed in the level and projected by one matrix (sky.h sky_city_build: placement x the skyline
// draw's view x its projection with a depth range of its own). The matrix is row-major for row
// vectors, so read as a GLSL column-major mat4 it is applied as clip * v. D3D clip space (y up) to
// Vulkan (y down), the near plane clips, the TAA jitter as geom.vert.
layout(push_constant) uniform PC {
    mat4 clip;
    vec4 haze;
    vec4 params;
    uvec4 cols;
} pc;
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in uint in_id;
layout(location = 0) out vec2 v_uv;
layout(location = 1) flat out uint v_id;
out float gl_ClipDistance[1];

void main() {
    vec4 c = pc.clip * vec4(in_pos, 1.0);
    gl_Position = vec4(c.x, -c.y, c.z, c.w);
    gl_ClipDistance[0] = c.z;
    if (gl_InstanceIndex != 0) {
        ivec2 j = ivec2(gl_InstanceIndex, gl_InstanceIndex << 16) >> 16;
        gl_Position.xy += vec2(j) * (1.0 / 1048576.0) * c.w;
    }
    v_uv = in_uv;
    v_id = in_id;
}
