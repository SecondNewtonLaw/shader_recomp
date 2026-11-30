; Fragment stage fixture: sample the harness image at (0.125, 0.125) with a bias
; of 1.0 and again without one, and export whether the bias reached level 1 in
; red. Level 0 holds 1..16 by texel and level 1 holds 101..104, so red is 1.0
; exactly when the biased sample read a level-1 texel.
.text
.globl bias
bias:
  v_mov_b32 v1, 0.125
  v_mov_b32 v2, 0.125
  v_mov_b32 v3, 1.0
  image_sample_b v[4:7], v[1:3], s[0:7], s[8:11] dmask:0xf dim:2d
  image_sample v[8:11], v[1:2], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v14, 0
  v_mov_b32 v16, 1.0
  v_sub_f32 v12, v4, v8
  v_cmp_gt_f32_e64 s0, v12, v14
  v_cndmask_b32 v13, v14, v16, s0
  v_mov_b32 v15, 0
  exp mrt0 v13, v14, v15, v16
  s_endpgm
