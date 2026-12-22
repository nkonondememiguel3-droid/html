#version 450
layout(location = 0) flat in vec4 v_rect;
layout(location = 1) flat in vec4 v_radii;
layout(location = 2) flat in vec4 v_widths;
layout(location = 3) flat in vec4 v_radii_y;
layout(location = 4) flat in uint v_state;
layout(location = 5) flat in vec4 v_color;
layout(location = 6) flat in vec4 v_uv;

struct State { // dl_state
  vec4 m, inv;
  vec2 move, inv_move;
  vec4 clip, clip_rx, clip_ry;
  uint outer, pad0, pad1, pad2;
};
layout(std430, set = 1, binding = 0) readonly buffer States { State states[]; };

// Glyph coverage, drawn 1:1: texel = uv origin + pixel offset in the rect.
layout(set = 0, binding = 0) uniform sampler2D u_atlas;
// Images: RGBA (straight alpha), stretched over the rect with bilinear
// filtering; each image has a 1-texel border copied from its edges, so
// samples near an edge blend with copies of it, never a neighbour.
layout(set = 0, binding = 1) uniform sampler2D u_images;
// Images with a texture of their own, such as videos.
layout(set = 0, binding = 2) uniform sampler2D u_textures[8];

layout(location = 0) out vec4 o_color;

// A pixel's centre in the coordinates of a state.
vec2 local(State s) {
  vec2 p = gl_FragCoord.xy;
  return vec2(dot(s.inv.xz, p), dot(s.inv.yw, p)) + s.inv_move;
}

// The size on screen, per unit, of a distance measured along n. `inv` is
// the state's: how local coordinates change from pixel to pixel.
float steepness(vec4 inv, vec2 n) {
  return length(vec2(dot(inv.xy, n), dot(inv.zw, n)));
}

// Signed distance in pixels from p to a box whose corners are quarter
// ellipses, with radii rx along x and ry along y (negative inside).
float sd_rounded_box(vec2 p, vec4 rect, vec4 rx, vec4 ry, vec4 inv) {
  vec2 half_size = rect.zw * 0.5;
  vec2 d = p - (rect.xy + half_size);
  vec2 r = d.x > 0.0 ? (d.y > 0.0 ? vec2(rx.z, ry.z) : vec2(rx.y, ry.y))
                     : (d.y > 0.0 ? vec2(rx.w, ry.w) : vec2(rx.x, ry.x));
  vec2 side = vec2(d.x < 0.0 ? -1.0 : 1.0, d.y < 0.0 ? -1.0 : 1.0);
  vec2 q = abs(d) - half_size;
  vec2 c = q + r;
  if (r.x > 0.0 && r.y > 0.0 && c.x > 0.0 && c.y > 0.0) {
    // in a corner: how far from 1 the ellipse's equation is, by its slope
    vec2 u = c / r;
    float k = length(u);
    return (k - 1.0) / steepness(inv, side * u / r / k);
  }
  q /= vec2(length(inv.xz), length(inv.yw));
  return q.x > 0.0 && q.y > 0.0 ? length(q) : max(q.x, q.y);
}

// Fraction of the pixel covered, from a distance in pixels.
float coverage(float dist) { return clamp(0.5 - dist, 0.0, 1.0); }

// The integral of a Gaussian, within 5e-4.
vec2 gauss_cdf(vec2 x, float sigma) {
  vec2 v = x / (sigma * 1.41421356);
  vec2 s = sign(v), a = abs(v);
  a = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a;
  a *= a;
  return 0.5 + 0.5 * (s - s / (a * a));
}

// How far a corner with radii rx, ry cuts into the row `dy` away from the
// edge its curve ends at.
float corner_inset(float rx, float ry, float dy) {
  if (rx <= 0.0 || dy >= ry)
    return 0.0;
  float k = 1.0 - dy / ry;
  return rx * (1.0 - sqrt(max(1.0 - k * k, 0.0)));
}

// A rounded box blurred with a Gaussian: exact along x, summed along y.
float blurred_box(vec2 p, vec4 rect, vec4 rx, vec4 ry, float sigma, vec4 inv) {
  if (rect.z <= 0.0 || rect.w <= 0.0)
    return 0.0;
  if (sigma < 0.4)
    return coverage(sd_rounded_box(p, rect, rx, ry, inv));
  float reach = 3.0 * sigma;
  float y0 = max(p.y - reach, rect.y), y1 = min(p.y + reach, rect.y + rect.w);
  if (y1 <= y0)
    return 0.0;
  const int N = 12;
  float h = (y1 - y0) / float(N), sum = 0.0;
  for (int i = 0; i < N; ++i) {
    float y = y0 + (float(i) + 0.5) * h;
    float top = y - rect.y, bottom = rect.y + rect.w - y;
    float left = max(corner_inset(rx.x, ry.x, top),
                     corner_inset(rx.w, ry.w, bottom));
    float right = max(corner_inset(rx.y, ry.y, top),
                      corner_inset(rx.z, ry.z, bottom));
    vec2 c = gauss_cdf(vec2(rect.x + rect.z - right - p.x,
                            rect.x + left - p.x), sigma);
    // the weight of this strip of rows, also exact
    vec2 w = gauss_cdf(vec2(y + 0.5 * h, y - 0.5 * h) - p.y, sigma);
    sum += max(c.x - c.y, 0.0) * (w.x - w.y);
  }
  return sum;
}

// box-shadow: v_rect is the box, v_widths the offset, spread and sigma.
vec4 grown(vec4 r, float by) { // square corners stay so
  return mix(max(r + by, 0.0), vec4(0.0), lessThanEqual(r, vec4(0.0)));
}
float shadow(vec2 p, bool inset, vec4 inv) {
  float spread = inset ? -v_widths.z : v_widths.z;
  vec4 rect = vec4(v_rect.xy + v_widths.xy - spread, v_rect.zw + 2.0 * spread);
  float blurred = blurred_box(p, rect, grown(v_radii, spread),
                              grown(v_radii_y, spread), v_widths.w, inv);
  float box = coverage(sd_rounded_box(p, v_rect, v_radii, v_radii_y, inv));
  return inset ? (1.0 - blurred) * box : blurred * (1.0 - box);
}

vec4 image_texel(vec2 t, int source) {
#define FROM(tex) textureLod(tex, t / vec2(textureSize(tex, 0)), 0.0)
  switch (source) {
  case 0: return FROM(u_images);
  case 1: return FROM(u_textures[0]);
  case 2: return FROM(u_textures[1]);
  case 3: return FROM(u_textures[2]);
  case 4: return FROM(u_textures[3]);
  case 5: return FROM(u_textures[4]);
  case 6: return FROM(u_textures[5]);
  case 7: return FROM(u_textures[6]);
  default: return FROM(u_textures[7]);
  }
}

// One texel of the glyph, 0 around it.
float glyph_texel(vec2 t) {
  bool inside = all(greaterThanEqual(t, vec2(0.0))) &&
                all(lessThan(t, v_uv.zw));
  return inside ? texelFetch(u_atlas, ivec2(v_uv.xy + t), 0).r : 0.0;
}

float glyph(vec2 p, State s) {
  if (s.m == vec4(1.0, 0.0, 0.0, 1.0))
    return glyph_texel(floor(p - v_rect.xy));
  // turned or scaled: between texels
  vec2 t = (p - v_rect.xy) / v_rect.zw * v_uv.zw - 0.5;
  vec2 at = floor(t), f = t - at;
  return mix(mix(glyph_texel(at), glyph_texel(at + vec2(1.0, 0.0)), f.x),
             mix(glyph_texel(at + vec2(0.0, 1.0)), glyph_texel(at + 1.0), f.x),
             f.y);
}

void main() {
  State s = states[v_state];
  vec2 p = local(s);
  float cov;
  vec4 w = v_widths; // top, right, bottom, left
  vec4 color = v_color;
  if (v_uv.z < 0.0) {
    vec2 size = vec2(-v_uv.z, v_uv.w);
    vec2 t = (p - v_rect.xy) / v_rect.zw * size; // texels into the image
    vec4 texel = image_texel(v_uv.xy + t, int(v_widths.x + 0.5));
    color = vec4(texel.rgb * v_color.rgb, texel.a * v_color.a);
    cov = coverage(sd_rounded_box(p, v_rect, v_radii, v_radii_y, s.inv));
  } else if (v_uv.z > 0.0) {
    cov = glyph(p, s);
  } else if (v_uv.w < 0.0) {
    cov = shadow(p, v_uv.w < -1.5, s.inv);
  } else {
    cov = coverage(sd_rounded_box(p, v_rect, v_radii, v_radii_y, s.inv));
  }

  if (v_uv.z == 0.0 && v_uv.w == 0.0 && any(greaterThan(w, vec4(0.0)))) {
    vec4 inner = vec4(v_rect.x + w.w, v_rect.y + w.x,
                      v_rect.z - w.w - w.y, v_rect.w - w.x - w.z);
    // The inner corners' radii: the outer ones less the border beside them.
    vec4 rx = max(v_radii - w.wyyw, 0.0), ry = max(v_radii_y - w.xxzz, 0.0);
    cov *= 1.0 - coverage(sd_rounded_box(p, inner, rx, ry, s.inv));
  }

  cov *= coverage(sd_rounded_box(p, s.clip, s.clip_rx, s.clip_ry, s.inv));
  while (s.outer != 0xFFFFFFFFu) {
    s = states[s.outer];
    cov *= coverage(sd_rounded_box(local(s), s.clip, s.clip_rx, s.clip_ry,
                                   s.inv));
  }
  // Premultiplied output, blended with ONE / ONE_MINUS_SRC_ALPHA.
  o_color = vec4(color.rgb * color.a, color.a) * cov;
}
