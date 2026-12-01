; v_fma_legacy_f32: D = S0 * S1 + S2, with the legacy multiply rule - a zero
; operand makes the product +0, so the sign of a zero is dropped before the add.
;   dword 0: 2.0 * 3.0 + 1.0 = 7.0            (0x40e00000)
;   dword 1: -0.0 * 5.0 + 0.0 = +0.0          (0x00000000; the legacy rule, not
;            the IEEE product -0.0 which would give -0.0 + 0.0 = +0.0 as well,
;            so a third case pins the sign)
;   dword 2: -0.0 * 5.0 + -1.0 = -1.0         (0xbf800000)
.text
.globl fmalegacy
fmalegacy:
  v_mov_b32 v0, 2.0
  v_mov_b32 v1, 3.0
  v_mov_b32 v2, 1.0
  v_fma_legacy_f32 v3, v0, v1, v2

  v_mov_b32 v4, -0.0
  v_mov_b32 v5, 5.0
  v_mov_b32 v6, 0.0
  v_fma_legacy_f32 v7, v4, v5, v6

  v_mov_b32 v8, -1.0
  v_fma_legacy_f32 v9, v4, v5, v8

  v_mov_b32 v20, 0
  global_store_dword v20, v3, s[0:1]
  v_mov_b32 v21, 4
  global_store_dword v21, v7, s[0:1]
  v_mov_b32 v22, 8
  global_store_dword v22, v9, s[0:1]
  s_endpgm
