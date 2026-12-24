#version 450
// --motion-blur: the blurred scene (binding 3: mblur.frag's result, at the target's size) drawn back into the
// frame as is, in the frame's own pass (the depth was sampled, not attached, while it was made).
layout(set = 0, binding = 3) uniform sampler2D out_tex;
layout(location = 0) out vec4 o;
void main() {
    o = texelFetch(out_tex, ivec2(gl_FragCoord.xy), 0);
}
