#version 450
// One instance = one rounded box (filled or bordered) in a space of its own,
// with a rounded clip.
// Attribute layout matches dl_instance in dl_encode.h.
layout(location = 0) in vec4 i_rect;       // x, y, w, h
layout(location = 1) in vec4 i_radii;      // tl, tr, br, bl along x
layout(location = 2) in vec4 i_radii_y;    // and along y
layout(location = 3) in vec4 i_widths;     // top, right, bottom, left;
                                           // shadows: dx, dy, spread, sigma
layout(location = 4) in vec4 i_color;      // R8G8B8A8_UNORM, straight alpha
layout(location = 5) in vec4 i_uv;         // glyphs: atlas texels x, y, w, h
layout(location = 6) in uint i_state;

struct State { // dl_state
  vec4 m, inv;
  vec2 move, inv_move;
  vec4 clip, clip_rx, clip_ry;
  uint outer, pad0, pad1, pad2;
};
layout(std430, set = 1, binding = 0) readonly buffer States { State states[]; };

layout(push_constant) uniform Push { vec2 viewport; } pc;

layout(location = 0) flat out vec4 v_rect;
layout(location = 1) flat out vec4 v_radii;
layout(location = 2) flat out vec4 v_widths;
layout(location = 3) flat out vec4 v_radii_y;
layout(location = 4) flat out uint v_state;
layout(location = 5) flat out vec4 v_color;
layout(location = 6) flat out vec4 v_uv;

const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1),
                               vec2(0, 1), vec2(1, 0), vec2(1, 1));

void main() {
  // Cover the box plus one pixel for anti-aliasing, but never more than the
  // clip, so clipped content costs no fragment work.
  State s = states[i_state];
  vec2 aa = vec2(length(s.inv.xz), length(s.inv.yw)); // a pixel, in here
  vec2 from = i_rect.xy, to = i_rect.xy + i_rect.zw;
  if (i_uv.z == 0.0 && i_uv.w == -1.0) { // an outer shadow: where it falls
    float grow = i_widths.z + 3.0 * i_widths.w;
    from += i_widths.xy - grow;
    to += i_widths.xy + grow;
  }
  vec2 lo = max(from, s.clip.xy) - aa;
  vec2 hi = min(to, s.clip.xy + s.clip.zw) + aa;
  vec2 p = mix(lo, hi, corners[gl_VertexIndex]);
  p = vec2(dot(s.m.xz, p), dot(s.m.yw, p)) + s.move;
  gl_Position = vec4(p / pc.viewport * 2.0 - 1.0, 0.0, 1.0);

  v_rect = i_rect;
  v_radii = i_radii;
  v_widths = i_widths;
  v_radii_y = i_radii_y;
  v_state = i_state;
  v_color = i_color;
  v_uv = i_uv;
}
