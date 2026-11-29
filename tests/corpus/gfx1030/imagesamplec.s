; image_sample_c compares the sampled texel against a reference value, which
; needs a comparison sampler: the harness has none, so this must refuse by name.
.text
.globl imagesamplec
imagesamplec:
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0.5
  image_sample_c v[0:3], v[4:6], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v10, 0
  global_store_dword v10, v0, s[0:1]
  s_endpgm
