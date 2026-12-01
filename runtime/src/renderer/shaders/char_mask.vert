#version 450
// Character mask (renderer_rain_chars_on): the frame's skinned character draws again, depth only,
// with the main pass's transform (geom.vert: D3D clip space, y negated). No fragment shader.
layout(location = 0) in vec4 in_pos;
out float gl_ClipDistance[1];   // near-plane clip, see geom.vert
void main() {
    gl_Position = vec4(in_pos.x, -in_pos.y, in_pos.z, in_pos.w);
    gl_ClipDistance[0] = in_pos.z;
    // --taa (renderer_taa): the frame's jitter packed in firstInstance as in geom.vert; 0 = none.
    if (gl_InstanceIndex != 0) {
        ivec2 j = ivec2(gl_InstanceIndex, gl_InstanceIndex << 16) >> 16;
        gl_Position.xy += vec2(j) * (1.0 / 1048576.0) * gl_Position.w;
    }
}
