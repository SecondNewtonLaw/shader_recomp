; image_sample_b adds a bias to the level the implementation computes from
; derivatives. SR.VkRun's image holds 1..16 in level 0 and 101..104 in level 1,
; and a compute invocation has no cross-invocation derivative, so the computed
; level is zero and bias 1.0 selects level 1 while the plain sample stays at
; level 0. The three stored words must differ between the two.
.text
.globl imagesampleb
imagesampleb:
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 1.0
  image_sample_b v[0:3], v[4:6], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v12, 0.125
  v_mov_b32 v13, 0.125
  image_sample v[16:19], v[12:13], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  v_mov_b32 v20, 4
  global_store_dword v20, v1, s[0:1]
  v_mov_b32 v20, 8
  global_store_dword v20, v16, s[0:1]
  s_endpgm
