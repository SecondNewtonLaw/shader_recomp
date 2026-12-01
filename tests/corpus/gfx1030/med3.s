; v_med3_f32: the median of three floats.
;   dword 0: median(-3, 2, 7) = 2.0
;   dword 1: median(5, -1, 3) = 3.0
.text
.globl med3
med3:
  v_mov_b32 v0, -3.0
  v_mov_b32 v1, 2.0
  v_mov_b32 v2, 7.0
  v_med3_f32 v3, v0, v1, v2
  v_mov_b32 v4, 5.0
  v_mov_b32 v5, -1.0
  v_mov_b32 v6, 3.0
  v_med3_f32 v7, v4, v5, v6
  v_mov_b32 v10, 0
  global_store_dword v10, v3, s[0:1]
  v_mov_b32 v11, 4
  global_store_dword v11, v7, s[0:1]
  s_endpgm
