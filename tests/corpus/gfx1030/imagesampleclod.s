; image_sample_c_l compares a depth reference against a texel of a chosen level.
; The harness depth surface holds 0.5 in level 0 and 0.9 in level 1, so the same
; reference of 0.7 compares false at level 0 (0.0) and true at level 1 (1.0); a
; lift that ignored the level would return the same value twice.
.text
.globl imagesampleclod
imagesampleclod:
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0.7
  v_mov_b32 v7, 1.0
  image_sample_c_l v[0:3], v[4:7], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v12, 0.125
  v_mov_b32 v13, 0.125
  v_mov_b32 v14, 0.7
  v_mov_b32 v15, 0.0
  image_sample_c_l v[16:19], v[12:15], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  v_mov_b32 v20, 4
  global_store_dword v20, v16, s[0:1]
  s_endpgm
