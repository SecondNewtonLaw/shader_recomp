; image_sample_c_d compares a depth reference against a texel chosen by the
; gradient pair. The harness depth surface holds 0.5 in level 0 and 0.9 in
; level 1, so the same reference of 0.7 compares true when the gradient selects
; level 1 (0.5 texels per unit over a 4x4 level 0 gives LOD 1) and false when the
; gradients are zero and the level stays 0.
.text
.globl imagesamplecd
imagesamplecd:
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0.7
  v_mov_b32 v7, 0.5
  v_mov_b32 v8, 0
  v_mov_b32 v9, 0
  v_mov_b32 v10, 0
  image_sample_c_d v[0:3], v[4:10], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v12, 0.125
  v_mov_b32 v13, 0.125
  v_mov_b32 v14, 0.7
  v_mov_b32 v15, 0
  v_mov_b32 v16, 0
  v_mov_b32 v17, 0
  v_mov_b32 v18, 0
  image_sample_c_d v[20:23], v[12:18], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v30, 0
  global_store_dword v30, v0, s[0:1]
  v_mov_b32 v30, 4
  global_store_dword v30, v20, s[0:1]
  s_endpgm
