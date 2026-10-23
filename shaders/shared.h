#ifndef SRC_SHARED_H_
#define SRC_SHARED_H_
// 12 x 32-bit values pushed by the add-on as root constants at b13, space50
struct ShaderInjectData {
  float hide_watermark;
  float hide_uid;
  float debug_view;
  float screen_width;
  float screen_height;
  float uid_left;     // UID box, in 0..1 of screen width/height
  float uid_top;
  float uid_right;
  float uid_bottom;
  float padding0;
  float padding1;
  float padding2;
};
#ifndef __cplusplus
cbuffer shader_injection : register(b13, space50) {
  ShaderInjectData shader_injection : packoffset(c0);
}
#endif
#endif
