; v_madak_f32 / v_fmaak_f32: D = S0 * S1 + literal, eight-byte VOP2 forms whose
; addend is a 32-bit literal.
;   dword 0: 2.0 * 3.0 + 1.0 = 7.0    (0x40e00000)
;   dword 1: 2.0 * 3.0 + 0.5 = 6.5    (0x40d00000)
.text
.globl madak
madak:
  v_mov_b32 v0, 2.0
  v_mov_b32 v1, 3.0
  v_madak_f32 v2, v0, v1, 1.0
  v_fmaak_f32 v3, v0, v1, 0.5
  v_mov_b32 v20, 0
  global_store_dword v20, v2, s[0:1]
  v_mov_b32 v21, 4
  global_store_dword v21, v3, s[0:1]
  s_endpgm
