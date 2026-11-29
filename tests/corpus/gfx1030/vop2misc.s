; v_dot2c_f32_f16, v_dot4c_i32_i8, v_mul_legacy_f32 and v_cvt_pkrtz_f16_f32.
; The pack truncates: 1.00146484375 lies between two halves and round-to-zero
; gives 0x3C01 where a nearest conversion would give 0x3C02, and 65536 overflows
; to an infinity.
.text
.globl vop2misc
vop2misc:
  ; dot2c: 1.0*3.0 + 2.0*4.0 + 0.5 = 11.5
  v_mov_b32 v0, 0.5
  v_mov_b32 v1, 0x40003C00
  v_mov_b32 v2, 0x44004200
  v_dot2c_f32_f16 v0, v1, v2
  ; dot4c: (1,2,3,4) . (1,1,1,1) + 5 = 15
  v_mov_b32 v3, 5
  v_mov_b32 v4, 0x04030201
  v_mov_b32 v5, 0x01010101
  v_dot4c_i32_i8 v3, v4, v5
  ; mul_legacy: 0 * inf = 0 where IEEE would give NaN
  v_mov_b32 v6, 0
  v_mov_b32 v7, 0x7F800000
  v_mul_legacy_f32 v6, v6, v7
  ; and ordinary values still multiply: 2 * 3 = 6
  v_mov_b32 v8, 2.0
  v_mov_b32 v9, 3.0
  v_mul_legacy_f32 v8, v8, v9
  ; pkrtz: (1.0, 1.00146484375) -> 0x3C00, 0x3C01
  v_mov_b32 v10, 1.0
  v_mov_b32 v11, 1.00146484375
  v_cvt_pkrtz_f16_f32 v10, v10, v11
  ; pkrtz: (-2.5, 65536.0) -> 0xC100, 0x7C00 (overflows to infinity)
  v_mov_b32 v12, -2.5
  v_mov_b32 v13, 65536.0
  v_cvt_pkrtz_f16_f32 v12, v12, v13
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  v_mov_b32 v20, 4
  global_store_dword v20, v3, s[0:1]
  v_mov_b32 v20, 8
  global_store_dword v20, v6, s[0:1]
  v_mov_b32 v20, 12
  global_store_dword v20, v8, s[0:1]
  v_mov_b32 v20, 16
  global_store_dword v20, v10, s[0:1]
  v_mov_b32 v20, 20
  global_store_dword v20, v12, s[0:1]
  s_endpgm
