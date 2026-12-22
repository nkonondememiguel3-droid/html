#version 450
// One instance = one rounded box (filled or bordered) with a rounded clip.
// Attribute layout matches dl_instance in dl_encode.h.
layout(location = 0) in vec4 i_rect;       // x, y, w, h
layout(location = 1) in vec4 i_radii;      // tl, tr, br, bl
layout(location = 2) in vec4 i_widths;     // top, right, bottom, left;
                                           // shadows: dx, dy, spread, sigma
layout(location = 3) in vec4 i_clip;       // x, y, w, h
layout(location = 4) in vec4 i_clip_radii; // tl, tr, br, bl
layout(location = 5) in vec4 i_color;      // R8G8B8A8_UNORM, straight alpha
layout(location = 6) in vec4 i_uv;         // glyphs: atlas texels x, y, w, h

layout(push_constant) uniform Push { vec2 viewport; } pc;

layout(location = 0) flat out vec4 v_rect;
layout(location = 1) flat out vec4 v_radii;
layout(location = 2) flat out vec4 v_widths;
layout(location = 3) flat out vec4 v_clip;
layout(location = 4) flat out vec4 v_clip_radii;
layout(location = 5) flat out vec4 v_color;
layout(location = 6) flat out vec4 v_uv;

const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1),
                               vec2(0, 1), vec2(1, 0), vec2(1, 1));

void main() {
  // Cover the box plus one pixel for anti-aliasing, but never more than the
  // clip, so clipped content costs no fragment work.
  vec2 from = i_rect.xy, to = i_rect.xy + i_rect.zw;
  if (i_uv.z == 0.0 && i_uv.w == -1.0) { // an outer shadow: where it falls
    float grow = i_widths.z + 3.0 * i_widths.w;
    from += i_widths.xy - grow;
    to += i_widths.xy + grow;
  }
  vec2 lo = max(from - 1.0, i_clip.xy - 1.0);
  vec2 hi = min(to + 1.0, i_clip.xy + i_clip.zw + 1.0);
  vec2 p = mix(lo, hi, corners[gl_VertexIndex]);
  gl_Position = vec4(p / pc.viewport * 2.0 - 1.0, 0.0, 1.0);

  v_rect = i_rect;
  v_radii = i_radii;
  v_widths = i_widths;
  v_clip = i_clip;
  v_clip_radii = i_clip_radii;
  v_color = i_color;
  v_uv = i_uv;
}
