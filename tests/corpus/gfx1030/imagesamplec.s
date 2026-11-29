; image_sample_c compares a depth reference against the sampled texel through the
; comparison sampler (compareOp LESS). SR.VkRun's depth surface holds 0.5, so a
; reference of 0.25 compares true (1.0) and 0.75 compares false (0.0); the two
; stored words must differ.
.text
.globl imagesamplec
imagesamplec:
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0.25
  image_sample_c v[0:3], v[4:6], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v12, 0.125
  v_mov_b32 v13, 0.125
  v_mov_b32 v14, 0.75
  image_sample_c v[16:19], v[12:14], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  v_mov_b32 v20, 4
  global_store_dword v20, v16, s[0:1]
  s_endpgm
