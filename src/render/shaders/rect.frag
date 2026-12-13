#version 450
layout(location = 0) flat in vec4 v_rect;
layout(location = 1) flat in vec4 v_radii;
layout(location = 2) flat in vec4 v_widths;
layout(location = 3) flat in vec4 v_clip;
layout(location = 4) flat in vec4 v_clip_radii;
layout(location = 5) flat in vec4 v_color;
layout(location = 6) flat in vec4 v_uv;

// Glyph coverage, drawn 1:1: texel = uv origin + pixel offset in the rect.
layout(set = 0, binding = 0) uniform sampler2D u_atlas;
// Images: RGBA (straight alpha), stretched over the rect with bilinear
// filtering; each image has a 1-texel border copied from its edges, so
// samples near an edge blend with copies of it, never a neighbour.
layout(set = 0, binding = 1) uniform sampler2D u_images;

layout(location = 0) out vec4 o_color;

// Signed distance from p to a box with per-corner radii (negative inside).
float sd_rounded_box(vec2 p, vec4 rect, vec4 r) {
  vec2 half_size = rect.zw * 0.5;
  vec2 d = p - (rect.xy + half_size);
  float radius = d.x > 0.0 ? (d.y > 0.0 ? r.z : r.y)
                           : (d.y > 0.0 ? r.w : r.x);
  radius = min(radius, min(half_size.x, half_size.y));
  vec2 q = abs(d) - half_size + radius;
  return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - radius;
}

// Fraction of the pixel covered, from a distance in pixels.
float coverage(float dist) { return clamp(0.5 - dist, 0.0, 1.0); }

void main() {
  vec2 p = gl_FragCoord.xy; // pixel centre
  float cov;
  vec4 w = v_widths; // top, right, bottom, left
  vec4 color = v_color;
  if (v_uv.z < 0.0) {
    vec2 size = vec2(-v_uv.z, v_uv.w);
    vec2 t = (p - v_rect.xy) / v_rect.zw * size; // texels into the image
    vec4 texel = texture(u_images, (v_uv.xy + t) / vec2(textureSize(u_images, 0)));
    color = vec4(texel.rgb * v_color.rgb, texel.a * v_color.a);
    cov = coverage(sd_rounded_box(p, v_rect, v_radii));
  } else if (v_uv.z > 0.0) {
    vec2 t = floor(p - v_rect.xy);
    bool inside = all(greaterThanEqual(t, vec2(0.0))) &&
                  all(lessThan(t, v_rect.zw));
    cov = inside ? texelFetch(u_atlas, ivec2(v_uv.xy + t), 0).r : 0.0;
  } else {
    cov = coverage(sd_rounded_box(p, v_rect, v_radii));
  }

  if (v_uv.z == 0.0 && any(greaterThan(w, vec4(0.0)))) {
    vec4 inner = vec4(v_rect.x + w.w, v_rect.y + w.x,
                      v_rect.z - w.w - w.y, v_rect.w - w.x - w.z);
    // Inner corner radius = outer radius minus the wider adjacent border.
    vec4 inner_r = max(v_radii - vec4(max(w.w, w.x), max(w.x, w.y),
                                      max(w.y, w.z), max(w.z, w.w)), 0.0);
    cov *= 1.0 - coverage(sd_rounded_box(p, inner, inner_r));
  }

  cov *= coverage(sd_rounded_box(p, v_clip, v_clip_radii));
  // Premultiplied output, blended with ONE / ONE_MINUS_SRC_ALPHA.
  o_color = vec4(color.rgb * color.a, color.a) * cov;
}
