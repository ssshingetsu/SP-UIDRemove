// Unreal Engine Slate text (font) shader - draws ALL UI text.
// Patched: removes the rotated watermark pattern and the UID text, keeps everything else.
#include "./shared.h"

Texture2D<float4> GlyphAtlas : register(t0);
SamplerState GlyphSampler : register(s0);

cbuffer $Globals : register(b0) {
  float4 GammaAndAlphaValues;  // x = gamma, y = gamma enabled, z = invert alpha, w = contrast
};

float4 main(
  noperspective float4 SV_Position : SV_Position,
  linear float4 COLOR : COLOR,
  linear float4 COLOR_1 : COLOR1,
  linear float4 ORIGINAL_POSITION : ORIGINAL_POSITION,
  linear float2 TEXCOORD : TEXCOORD,
  linear float4 TEXCOORD_1 : TEXCOORD1) : SV_Target {

  // ---------------- PATCH START ----------------
  bool remove = false;

  // 1) Watermark: the pattern is drawn at an angle. Normal text is straight.
  //    Measure how "tilted" this letter is on screen.
  float2 dx = ddx(TEXCOORD_1.xy);
  float2 dy = ddy(TEXCOORD_1.xy);
  float tilt = (abs(dx.y) + abs(dy.x)) / (abs(dx.x) + abs(dy.y) + 1e-8f);
  if (shader_injection.hide_watermark != 0.f && tilt > 0.05f) remove = true;

  // 2) UID: text inside a box (fractions of screen width/height, 0,0 = top-left).
  if (shader_injection.hide_uid != 0.f && shader_injection.screen_height > 0.f) {
    float2 uv = SV_Position.xy / float2(shader_injection.screen_width, shader_injection.screen_height);
    if (uv.x >= shader_injection.uid_left && uv.x <= shader_injection.uid_right
        && uv.y >= shader_injection.uid_top && uv.y <= shader_injection.uid_bottom) remove = true;
  }

  if (remove) {
    if (shader_injection.debug_view != 0.f) return float4(1.f, 0.f, 1.f, 1.f);  // magenta = would be hidden
    discard;
  }
  // ---------------- PATCH END ------------------

  // Original game code (unchanged)
  float alpha = GlyphAtlas.Sample(GlyphSampler, TEXCOORD_1.xy).w * COLOR.w;
  float3 color = COLOR.rgb;
  if (GammaAndAlphaValues.w != 1.f) {
    color = saturate((color - 0.25f) * GammaAndAlphaValues.w + 0.25f);
  }
  if (GammaAndAlphaValues.y != 1.f) {
    color = pow(color, GammaAndAlphaValues.x);
    color = select(color < 0.0031308f, color * 12.92f, 1.055f * pow(color, 1.f / 2.4f) - 0.055f);
  }
  alpha = alpha + GammaAndAlphaValues.z * (1.f - 2.f * alpha);
  return float4(color, alpha);
}
