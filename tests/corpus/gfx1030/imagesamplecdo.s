; image_sample_c_d_o compares a depth reference against a texel chosen by the
; gradient pair, with a user offset ahead of the coordinates. The harness depth
; surface holds 0.5 at level 0 and 0.9 at level 1, so a reference of 0.7 flips
; between the two: a gradient of 0.5 texels per unit over the 4x4 level 0 is
; LOD 1 (true) and zero gradients stay at level 0 (false). A lift that dropped
; the gradient pair would answer false twice.
.text
.globl imagesamplecdo
imagesamplecdo:
  ; offset 0, coordinates (0.125, 0.125), reference 0.7, gradient (0.5, 0), (0, 0)
  v_mov_b32 v4, 0
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0.125
  v_mov_b32 v7, 0.7
  v_mov_b32 v8, 0.5
  v_mov_b32 v9, 0
  v_mov_b32 v10, 0
  v_mov_b32 v11, 0
  image_sample_c_d_o v[0:3], v[4:11], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  ; the same sample with no gradient at all
  v_mov_b32 v24, 0
  v_mov_b32 v25, 0.125
  v_mov_b32 v26, 0.125
  v_mov_b32 v27, 0.7
  v_mov_b32 v28, 0
  v_mov_b32 v29, 0
  v_mov_b32 v30, 0
  v_mov_b32 v31, 0
  image_sample_c_d_o v[32:35], v[24:31], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v21, 4
  global_store_dword v21, v32, s[0:1]
  s_endpgm
