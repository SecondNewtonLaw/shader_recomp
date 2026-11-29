; image_sample_b is decoded but not translated: the sample-with-bias form needs
; a mip chain the model does not carry, so the lift must refuse it by name
; rather than read the bias as a coordinate.
.text
.globl imagesampleb
imagesampleb:
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0
  image_sample_b v[0:3], v[4:6], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v10, 0
  global_store_dword v10, v0, s[0:1]
  s_endpgm
