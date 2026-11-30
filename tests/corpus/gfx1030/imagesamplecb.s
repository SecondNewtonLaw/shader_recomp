; image_sample_c_b compares a depth reference against a texel chosen by a level
; bias. A compute invocation derives level zero, so the bias materialises as the
; explicit level: bias 1.0 selects the 0.9 surface and the 0.7 reference compares
; true, bias 0.0 stays at the 0.5 surface and compares false. A lift that dropped
; the bias would answer false twice.
.text
.globl imagesamplecb
imagesamplecb:
  ; coordinates (0.125, 0.125), reference 0.7, bias 1.0
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0.7
  v_mov_b32 v7, 1.0
  image_sample_c_b v[0:3], v[4:7], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  ; the same reference with a bias of zero
  v_mov_b32 v24, 0.125
  v_mov_b32 v25, 0.125
  v_mov_b32 v26, 0.7
  v_mov_b32 v27, 0.0
  image_sample_c_b v[28:31], v[24:27], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v21, 4
  global_store_dword v21, v28, s[0:1]
  s_endpgm
