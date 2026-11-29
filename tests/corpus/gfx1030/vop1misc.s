; v_cvt_flr_i32_f32, v_cvt_rpi_i32_f32 and v_ffbh_i32. The round-to-nearest
; cases avoid ties, whose direction the description does not state.
.text
.globl vop1misc
vop1misc:
  v_mov_b32 v1, 2.75
  v_cvt_flr_i32_f32 v2, v1
  v_mov_b32 v3, -2.25
  v_cvt_flr_i32_f32 v4, v3
  v_cvt_rpi_i32_f32 v5, v3
  v_cvt_rpi_i32_f32 v6, v1
  v_mov_b32 v7, 1
  v_ffbh_i32 v8, v7
  v_mov_b32 v9, 0x80000000
  v_ffbh_i32 v10, v9
  v_mov_b32 v11, 0
  v_ffbh_i32 v12, v11
  v_mov_b32 v13, 0xFFFFFFFE
  v_ffbh_i32 v14, v13
  v_mov_b32 v20, 0
  global_store_dword v20, v2, s[0:1]
  v_mov_b32 v20, 4
  global_store_dword v20, v4, s[0:1]
  v_mov_b32 v20, 8
  global_store_dword v20, v5, s[0:1]
  v_mov_b32 v20, 12
  global_store_dword v20, v6, s[0:1]
  v_mov_b32 v20, 16
  global_store_dword v20, v8, s[0:1]
  v_mov_b32 v20, 20
  global_store_dword v20, v10, s[0:1]
  v_mov_b32 v20, 24
  global_store_dword v20, v12, s[0:1]
  v_mov_b32 v20, 28
  global_store_dword v20, v14, s[0:1]
  s_endpgm
